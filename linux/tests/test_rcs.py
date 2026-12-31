# SPDX-License-Identifier: MIT
"""Tests of the init scripts (IMPLEMENTATION D.4, test_rcs.py row).

Static: linux/tools/check_rcs.py passes on the tree, and catches what it
should on planted faults.

Run against a fake root (THIMSY_ROOT) with fake tools (THIMSY_TOOLDIR,
rcs_fake_tool.py), unprivileged:
  * S00base picks the boot disk (mounted root, root=PARTUUID=, root=/dev/)
    and mounts only its data partition, never a second card's or the eMMC's,
    and makes the first-boot tree;
  * D60firstboot makes the image's GPT GUIDs random, makes the games
    partition and retires info on the boot disk only, and reaches the same
    end state after a power cut at any step;
  * S00base mounts the boot disk's info FAT and points the firmware loader at
    its firmware pack; S04board checks the board; D62fwcheck checks the pack
    once (docs/linux/DEVICE-CATALOG.md 6.2, 7);
  * S02props, S03modules and D05family (the family hook), D10cards;
  * D50ssh, ssh-gate and thimsy-ssh-passwd (decision OA-3);
  * the post-build runner and its two parts.

The scripts run with BusyBox sh when it is installed, else /bin/sh (dash on
Ubuntu); on Windows with Git for Windows' sh.exe, where the tests that need
symbolic links are skipped (Git Bash cannot make them without developer
mode). THIMSY_SH overrides the shell.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_rcs.py
    python3 linux/tests/test_rcs.py           (WSL, Python 3.8)
"""
from __future__ import annotations

import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import unittest
import uuid
from pathlib import Path, PurePosixPath
from typing import Any, Dict, List, Optional, Sequence, Tuple

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(LINUX / "tools"))

import check_rcs  # noqa: E402
import rcs_fake_tool as fake  # noqa: E402
from sha_crypt import sha512_crypt  # noqa: E402

OVERLAYS = [LINUX / "board" / "common" / "rootfs-overlay",
            LINUX / "board" / "rk3566" / "common" / "rootfs-overlay"]
INITD = "etc/init.d"

SHELLS = check_rcs.find_shells()
SH: Optional[List[str]] = SHELLS[0] if SHELLS else None
GIT = shutil.which("git")

RESERVED = fake.RESERVED
BASICDATA = fake.BASICDATA
LINUX_HOME = "933AC7E1-2EB4-4F13-B844-0E14E2AEF915"
LINUX_ROOT = "B921B045-1DF0-41C3-AF44-4C6F280D3FAE"
LINUX_DATA = "0FC63DAF-8483-4772-8E79-3D69D8477DE4"
MIB = 2048  # sectors of 512 bytes


def write_lf(path: Path, text: str) -> None:
    """Write text with LF line endings (Path.write_text has no newline= before 3.10)."""
    with open(str(path), "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def posix(p: Path) -> str:
    return p.as_posix()


def _probe_symlinks() -> bool:
    if SH is None:
        return False
    d = Path(tempfile.mkdtemp(prefix="rcs-ln-"))
    try:
        subprocess.run(SH + ["-c", 'ln -s /nonexistent/target "$1"', "sh",
                             posix(d / "l")], stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=30)
        return os.path.islink(d / "l")
    finally:
        shutil.rmtree(d, ignore_errors=True)


SYMLINKS = _probe_symlinks()
needs_sh = unittest.skipIf(SH is None, "no POSIX shell found")
needs_links = unittest.skipIf(not SYMLINKS, "this shell cannot make symbolic links here")

_TEMPLATE: List[Path] = []


def _template() -> Path:
    """The overlays merged once into a local temporary directory (copying
    from a WSL /mnt/c checkout for every test is slow), scripts executable,
    with rcs_fake_tool.py beside it."""
    if not _TEMPLATE:
        base = Path(tempfile.mkdtemp(prefix="test-rcs-template-"))
        import atexit
        atexit.register(shutil.rmtree, str(base), True)
        root = base / "root"
        for ov in OVERLAYS:
            shutil.copytree(str(ov), str(root), dirs_exist_ok=True)
        for p in list((root / "etc/init.d").rglob("*")) + list(
                (root / "usr/share/thimsy/family").glob("*/hook")):
            if p.is_file():
                os.chmod(str(p), 0o755)
        shutil.copy(str(HERE / "rcs_fake_tool.py"), str(base / "rcs_fake_tool.py"))
        _TEMPLATE.append(root)
    return _TEMPLATE[0]


INFO_FS = {"type": "vfat", "label": "THIMSY-INFO", "complete": True}
# RK3566's info, the FAT that holds the firmware pack (board/rk3566/card.conf's CARD_INFO_MIB,
# DEVICE-CATALOG.md 6.1). D60 does not depend on it: games starts from the last entry's end.
INFO_SIZE = 64 * MIB


def image_parts(uuid_prefix: str, pinned: bool = False) -> Dict[str, Dict[str, Any]]:
    """Entries 1 to 5 of the written image (IMPLEMENTATION E.6), with spares; info (entry 5,
    OA-2) is basic data with its FAT, RK3566's 64 MiB (INFO_SIZE). The GUIDs are version 4 (random, as the installer or
    D60 leaves them), or with pinned=True version 5, as the image carries them (OA-9)."""
    layout = [("uboot", 16 * MIB, 8 * MIB, RESERVED), ("boot", 0, 40 * MIB, RESERVED),
              ("root", 0, 512 * MIB, LINUX_ROOT), ("data", 0, 128 * MIB, LINUX_HOME),
              ("info", 0, INFO_SIZE, BASICDATA)]
    parts = {}
    pos = 0
    spare = {"uboot": 8 * MIB, "boot": 40 * MIB, "root": 0, "data": 0, "info": 0}
    for n, (name, first, size, typ) in enumerate(layout, 1):
        pos = max(pos, first)
        parts[str(n)] = {"start": pos, "size": size, "type": typ,
                         "uuid": "%s-0000-%d000-8000-00000000000%d" % (
                             uuid_prefix, 5 if pinned else 4, n),
                         "name": name, "fs": dict(INFO_FS) if name == "info" else None}
        pos += size + spare[name]
    return parts


DATA_END = 16 * MIB + 8 * MIB + 8 * MIB + 40 * MIB + 40 * MIB + 512 * MIB + 128 * MIB
IMAGE_END = DATA_END + INFO_SIZE   # the end of info, the image's last entry
# The written image ends 1 MiB after info (rk3566/genimage.cfg's size: 809 MiB, its
# backup GPT in the last 33 sectors) and games starts 2 MiB after info (810 MiB there).
IMAGE_SECTORS = IMAGE_END + MIB
GAMES_START = IMAGE_END + 2 * MIB


class World:
    """A fake root: /proc, /sys, /dev with fake disks, the overlay, fake tools."""

    PY_TOOLS = ["sfdisk", "partx", "mkfs.exfat", "thimsy-readfile"]
    SH_TOOLS = ["mount", "umount", "e2fsck", "sync", "fsync", "modprobe", "thimsy-prop",
                "thimsy-padd", "amixer", "alsactl", "dd", "chown", "chattr", "dropbear",
                "dropbearkey", "tcpsvd", "dbus-daemon", "dbus-uuidgen", "bluetoothd", "flock",
                "sha256sum", "thimsy-btagent", "bluealsa", "thimsy-btaudio", "poweroff", "reboot"]
    # The trivial fakes: log the call (as rcs_fake_tool.log_call does), fail
    # without an effect after a power cut, and do the little each one does.
    SH_FAKE = r"""#!/bin/sh
tool=${0##*/}
R=${THIMSY_ROOT:-}
note=
[ -e "$R/.powercut" ] && note="no power"
# The line in one write: two tools may run beside each other, and pieces of their lines would mix.
line="$tool	$note"
for a in "$@"; do line="$line	$a"; done
printf '%s\n' "$line" >> "$THIMSY_FAKE_LOG"
[ -n "$note" ] && exit 1
# .umount-busy: how many more times umount is refused.
if [ "$tool" = umount ] && [ -f "$R/.umount-busy" ]; then
	read -r n < "$R/.umount-busy"
	[ "$n" -le 0 ] || { echo $((n - 1)) > "$R/.umount-busy"; exit 1; }
fi
# A daemon that stays: stay puts it in the fake /proc under its own pid, run_on
# lasts until TERM (or until the test's folder goes).
stay() {
	mkdir -p "$R/proc/$$"
	printf '%s\n' "$tool" > "$R/proc/$$/comm"
	trap 'rm -rf "$R/proc/$$"; exit 0' TERM
}
run_on() {
	while [ -d "$R/proc/$$" ]; do
		sleep 0.1
	done
}
case $tool in
tcpsvd | umount | fsync)
	# THIMSY_FAKE_FAIL=tcpsvd: it cannot listen; =umount: the unbind fails; =fsync: a write error.
	case " ${THIMSY_FAKE_FAIL:-} " in
	*" $tool "*) exit 1 ;;
	esac
	;;
mount)
	case " ${THIMSY_FAKE_FAIL:-} " in
	*" mount-ext4 "*) [ "$1 $2" = "-t ext4" ] && exit 32 ;;
	*" mount-vfat "*) [ "$1 $2" = "-t vfat" ] && exit 32 ;;
	*" mount-exfat "*) [ "$1 $2" = "-t exfat" ] && exit 32 ;;
	esac
	;;
modprobe)
	# .hold-MODULE: the driver's load hangs while the file is there (10 s at most).
	n=0
	while [ -e "$R/.hold-$1" ] && [ "$n" -lt 100 ]; do
		sleep 0.1
		n=$((n + 1))
	done
	case " ${THIMSY_FAKE_FAIL:-} " in
	*" $1 "*) exit 1 ;;
	esac
	;;
chattr)
	# "chattr -i DIR": the tests' immutable folder is one its owner cannot write.
	[ "$1" = -i ] && chmod u+w "$2"
	;;
sha256sum)
	# the real one (the fake's directory is not on PATH)
	exec sha256sum "$@"
	;;
dd)
	# The disk's bytes are dev/<disk>.img (rcs_fake_tool.py); none: a blank
	# disk (zeros). A partition's node reads its disk's bytes from the
	# partition's start (sys/class/block/<disk>/<partition>/start, in 512-byte
	# sectors; the scripts read with bs=512). THIMSY_FAKE_FAIL=dd: a read error.
	case " ${THIMSY_FAKE_FAIL:-} " in
	*" dd "*) exit 1 ;;
	esac
	img= pstart=0 skipped=
	for a in "$@"; do
		case $a in
		if=*)
			f=${a#if=}
			if [ -f "$f.img" ]; then
				img=$f.img
			else
				for s in "$R"/sys/class/block/*/"${f##*/}"/start; do
					[ -f "$s" ] || continue
					d=${s%/*}
					d=${d%/*}
					[ -f "$R/dev/${d##*/}.img" ] || continue
					img=$R/dev/${d##*/}.img
					read -r pstart < "$s"
				done
			fi
			;;
		esac
	done
	n=$#
	while [ "$n" -gt 0 ]; do
		a=$1
		shift
		n=$((n - 1))
		case $a in
		if=*) a=if=${img:-/dev/zero} ;;
		skip=*)
			a=skip=$((${a#skip=} + pstart))
			skipped=1
			;;
		esac
		set -- "$@" "$a"
	done
	[ -n "$skipped" ] || set -- "$@" "skip=$pstart"
	exec dd "$@"
	;;
alsactl)
	# store as the real one does: STATE.new beside the state, opened
	# following links, then renamed over the state.
	if [ "${1:-}" = -f ] && [ "${3:-}" = store ]; then
		printf 'stored\n' > "$2.new" && mv -f "$2.new" "$2"
	fi
	;;
dbus-daemon)
	# The bus is up once its socket is (D35bluetooth waits for it).
	case " ${THIMSY_FAKE_FAIL:-} " in
	*" dbus "*) exit 1 ;;
	esac
	stay
	mkdir -p "$R/run/dbus"
	: > "$R/run/dbus/system_bus_socket"
	run_on
	;;
bluetoothd)
	# THIMSY_FAKE_FAIL=bluetoothd: it says why and ends at once.
	case " ${THIMSY_FAKE_FAIL:-} " in
	*" bluetoothd "*)
		echo "the fake bluetoothd cannot work" >&2
		exit 1
		;;
	esac
	stay
	run_on
	;;
dropbearkey)
	while [ "$#" -gt 1 ]; do
		[ "$1" = -f ] && { printf 'key\n' > "$2"; break; }
		shift
	done
	;;
thimsy-prop)
	if [ "${1:-}" = boot ]; then
		mkdir -p "$R/run/thimsy/props/ro"
		[ -n "${THIMSY_FAKE_FAMILY:-}" ] &&
			printf '%s\n' "$THIMSY_FAKE_FAMILY" > "$R/run/thimsy/props/ro/ro.thimsy.family"
		[ -n "${THIMSY_FAKE_MODULES:-}" ] &&
			printf '%s\n' "$THIMSY_FAKE_MODULES" > "$R/run/thimsy/props/ro/ro.thimsy.modules"
		# THIMSY_FAKE_FAIL=thimsy-prop: sealed, with warnings (exit 2);
		# =thimsy-prop-io: it failed (exit 1).
		case " ${THIMSY_FAKE_FAIL:-} " in
		*" thimsy-prop "*) exit 2 ;;
		*" thimsy-prop-io "*) exit 1 ;;
		esac
	elif [ "${1:-}" = set ]; then
		mkdir -p "$R/run/thimsy/props"
		printf '%s' "$3" > "$R/run/thimsy/props/$2"
	fi
	;;
esac
exit 0
"""

    def __init__(self, tmp: Path) -> None:
        self.tmp = tmp
        self.root = tmp / "root"
        self.bin = tmp / "bin"
        self.log = tmp / "tools.log"
        self.disks: List[str] = []
        shutil.copytree(str(_template()), str(self.root))
        for d in ("proc/self", "sys/class/block", "dev", "run", "tmp", "storage"):
            (self.root / d).mkdir(parents=True, exist_ok=True)
        self.write("proc/uptime", "1.25 0.50\n")
        self.write("proc/mounts", "/dev/root / erofs ro,relatime 0 0\n")
        self.write("dev/null", "")
        self.write("dev/kmsg", "")
        # The kernel's random GUIDs (the fake sfdisk writes a new one after each GUID write).
        self.write("proc/sys/kernel/random/uuid", str(uuid.uuid4()) + "\n")
        self.bin.mkdir()
        py = posix(Path(sys.executable))
        # A local copy, run isolated (-I -S): starting Python with its script
        # on a 9P mount (WSL's /mnt/c) costs a second per call.
        tool = self.bin / "rcs_fake_tool.py"
        shutil.copy(str(_template().parent / "rcs_fake_tool.py"), str(tool))
        for name in self.PY_TOOLS + self.SH_TOOLS:
            p = self.bin / name
            if name in self.PY_TOOLS:
                text = '#!/bin/sh\nexec "%s" -I -S "%s" %s "$@"\n' % (py, posix(tool), name)
            else:
                text = self.SH_FAKE
            write_lf(p, text)
            os.chmod(str(p), 0o755)
        # thimsy-splash runs beside the scripts, so it notes its start outside the calls' order.
        write_lf(self.bin / "thimsy-splash", '#!/bin/sh\necho started 2>/dev/null >> "$THIMSY_ROOT/splash-started"\n')
        os.chmod(str(self.bin / "thimsy-splash"), 0o755)
        # cryptpw: logged (its arguments only: the password comes on stdin), then a real
        # SHA-512 crypt with a fixed salt (sha_crypt.py). THIMSY_FAKE_FAIL=cryptpw: it fails.
        shutil.copy(str(HERE / "sha_crypt.py"), str(self.bin / "sha_crypt.py"))
        write_lf(self.bin / "cryptpw", """#!/bin/sh
{ printf 'cryptpw\\t'; for a in "$@"; do printf '\\t%%s' "$a"; done; printf '\\n'; } >> "$THIMSY_FAKE_LOG"
case " ${THIMSY_FAKE_FAIL:-} " in
*" cryptpw "*) exit 1 ;;
esac
exec "%s" -I -S "%s" "$@"
""" % (py, posix(self.bin / "sha_crypt.py")))
        os.chmod(str(self.bin / "cryptpw"), 0o755)
        self.env_extra: Dict[str, str] = {}

    def write(self, rel: str, text: str) -> None:
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        write_lf(p, text)

    def read(self, rel: str) -> str:
        return (self.root / rel).read_text(encoding="utf-8")

    # disks ------------------------------------------------------------------
    def add_disk(self, name: str, minor: int, typ: Optional[str], parts: Dict[str, Any],
                 size_sectors: int, last_lba: Optional[int] = None) -> None:
        d = {"kind": "disk", "name": name, "sector_size": 512, "size_sectors": size_sectors,
             "first_lba": 34, "last_lba": last_lba if last_lba else size_sectors - 34,
             "removable_type": typ, "major": 179, "minor": minor, "parts": parts}
        fake.save_disk(self.root, d)
        fake.sync_kernel_view(self.root, name)
        self.disks.append(name)

    def disk(self, name: str) -> Dict[str, Any]:
        return fake.load_disk(self.root, name)

    def disk_bytes(self, name: str) -> bytes:
        return (self.root / "dev" / name).read_bytes()

    def standard(self, clone: bool = False) -> None:
        """eMMC with Android's table (one entry named data), the boot card in
        slot 1 (image smaller than the card), a second card in slot 2 with a
        data partition too (a clone of the image when clone=True)."""
        emmc = {}
        pos = 16 * MIB
        for n, nm in enumerate(["uboot", "misc", "boot", "system", "vendor", "metadata",
                                "data"], 1):
            emmc[str(n)] = {"start": pos, "size": 64 * MIB, "type": LINUX_DATA,
                            "uuid": "eeeeeeee-0000-4000-8000-00000000000%d" % n,
                            "name": nm, "fs": None}
            pos += 64 * MIB
        self.add_disk("mmcblk0", 0, "MMC", emmc, 64 * 1024 * MIB)
        self.add_disk("mmcblk1", 16, "SD", image_parts("11111111"), 16 * 1024 * MIB,
                      last_lba=IMAGE_SECTORS - 34)
        self.add_disk("mmcblk2", 32, "SD", image_parts("11111111" if clone else "22222222"),
                      32 * 1024 * MIB, last_lba=IMAGE_SECTORS - 34)

    def cmdline(self, text: str) -> None:
        self.write("proc/cmdline", text + "\n")

    def mounted_root(self, majmin: Optional[str]) -> None:
        p = self.root / "proc/self/mountinfo"
        if majmin is None:
            if p.exists():
                p.unlink()
            return
        self.write("proc/self/mountinfo",
                   "22 1 %s / / ro,relatime shared:1 - erofs /dev/root ro\n"
                   "23 22 0:5 / /dev rw,nosuid shared:2 - devtmpfs devtmpfs rw\n" % majmin)

    # running ------------------------------------------------------------------
    def popen(self, rel: str, *args: str) -> subprocess.Popen:
        """rel in the background, with run()'s environment."""
        assert SH is not None
        return subprocess.Popen(SH + [posix(self.root / rel)] + list(args), env=self._env(None),
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    def _env(self, env: Optional[Dict[str, str]]) -> Dict[str, str]:
        e = dict(os.environ)
        e.update({"THIMSY_ROOT": posix(self.root), "THIMSY_TOOLDIR": posix(self.bin),
                  "THIMSY_FAKE_LOG": posix(self.log), "LC_ALL": "C"})
        for k in ("THIMSY_FAKE_POWERCUT", "THIMSY_FAKE_FAIL", "THIMSY_FAKE_FAMILY",
                  "THIMSY_FAKE_MODULES"):
            e.pop(k, None)
        e.update(self.env_extra)
        if env:
            e.update(env)
        return e

    def run(self, rel: str, *args: str, env: Optional[Dict[str, str]] = None,
            check: bool = True) -> subprocess.CompletedProcess:
        assert SH is not None
        r = subprocess.run(SH + [posix(self.root / rel)] + list(args), env=self._env(env),
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=120)
        if check and r.returncode != 0:
            raise AssertionError("%s exited %d\nstdout:\n%s\nstderr:\n%s\nboot.log:\n%s" % (
                rel, r.returncode, r.stdout.decode(errors="replace"),
                r.stderr.decode(errors="replace"), self.boot_log()))
        return r

    def boot_log(self) -> str:
        p = self.root / "run/thimsy/log/boot.log"
        return p.read_text(encoding="utf-8") if p.exists() else ""

    def calls(self) -> List[Dict[str, Any]]:
        if not self.log.exists():
            return []
        root = posix(self.root)
        out = []
        # A line without its end yet is one a background script is still writing: not a call so far.
        for line in self.log.read_text(encoding="utf-8").split("\n")[:-1]:
            if not line:
                continue
            f = line.split("\t")
            rec: Dict[str, Any] = {"tool": f[0], "args": [a.replace(root, "") for a in f[2:]]}
            if f[1]:
                rec["note"] = f[1]
            out.append(rec)
        return out

    def clear_calls(self) -> None:
        if self.log.exists():
            self.log.unlink()

    def reboot(self) -> None:
        """A power cycle: /run empties, the kernel re-reads every table."""
        pc = self.root / ".powercut"
        if pc.exists():
            pc.unlink()
        run = self.root / "run"
        shutil.rmtree(str(run))
        run.mkdir()
        for d in self.disks:
            fake.sync_kernel_view(self.root, d)


class WorldCase(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = Path(tempfile.mkdtemp(prefix="test-rcs-"))
        self.w = World(self._tmp)

    def tearDown(self) -> None:
        shutil.rmtree(str(self._tmp), ignore_errors=True)

    def assertNoCallMentions(self, *names: str) -> None:
        for c in self.w.calls():
            for a in c["args"]:
                for n in names:
                    self.assertNotIn("/" + n, a, "call touched %s: %r" % (n, c))


# --- static -----------------------------------------------------------------------

class TestCheckRcsTree(unittest.TestCase):
    def test_tree_passes(self) -> None:
        rep = check_rcs.check(LINUX, use_git=GIT is not None)
        self.assertEqual(rep.problems, [], "\n".join(rep.problems))
        if not rep.shells:
            self.skipTest("sh -n not run: no POSIX shell (the rest passed)")

    def test_order_lists_match_scripts(self) -> None:
        initd = LINUX / "board/common/rootfs-overlay/etc/init.d"
        self.assertEqual(sorted(p.name for p in initd.glob("S*")), check_rcs.S_ORDER)
        self.assertEqual(sorted(p.name for p in (initd / "deferred").glob("D*")),
                         check_rcs.D_ORDER)


class TestCheckRcsFaults(unittest.TestCase):
    """check_rcs catches planted faults in a copy of the tree."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.pristine = Path(tempfile.mkdtemp(prefix="test-rcs-board-"))
        shutil.copytree(str(LINUX / "board"), str(cls.pristine / "board"))

    @classmethod
    def tearDownClass(cls) -> None:
        shutil.rmtree(str(cls.pristine), ignore_errors=True)

    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="test-rcs-chk-"))
        self.linux = self.tmp / "linux"
        shutil.copytree(str(self.pristine / "board"), str(self.linux / "board"))
        self.initd = self.linux / check_rcs.INITD

    def tearDown(self) -> None:
        shutil.rmtree(str(self.tmp), ignore_errors=True)

    def check(self, git: bool = False) -> List[str]:
        return check_rcs.check(self.linux, shells=[], use_git=git).problems

    def edit(self, rel: str, old: str, new: str) -> None:
        p = self.linux / rel
        text = p.read_text(encoding="utf-8")
        self.assertIn(old, text)
        write_lf(p, text.replace(old, new, 1))

    def append(self, path: Path, text: str) -> None:
        with open(path, "a", encoding="utf-8", newline="\n") as f:
            f.write(text)

    def test_copy_is_clean(self) -> None:
        self.assertEqual(self.check(), [])

    def test_bashisms(self) -> None:
        cases = ['if [[ -e /x ]]; then :; fi\n', 'function f { :; }\n', 'x=${y:1:2}\n',
                 'x=${y//a/b}\n', 'cat <<< "$x"\n', 'cmd &> /dev/null\n', 'a=(1 2)\n',
                 'echo -e "x"\n', 'source /etc/x\n', '[ "$a" == b ]\n', 'read -a x\n',
                 'x=$RANDOM\n', 'echo {a,b}\n', '((x = 1))\n', 'if ((x)); then :; fi\n',
                 'case "$1" in\nup) ((n = n + 1)) ;;\nesac\n', '( ((n = 1)) )\n',
                 'x=$((1 + ((2)))) && ((x))\n']
        for text in cases:
            with self.subTest(text=text):
                p = self.initd / "S03modules"
                orig = p.read_text(encoding="utf-8")
                self.append(p, text)
                probs = self.check()
                write_lf(p, orig)
                self.assertTrue(any("bashism" in m for m in probs), (text, probs))

    def test_comments_and_heredocs_ignored(self) -> None:
        self.append(self.initd / "rcK", "# [[ a == b ]] in a comment\ncat <<EOF\n[[ x ]]\nEOF\n")
        self.assertEqual(self.check(), [])

    def test_every_line_outside_a_heredoc_is_looked_at(self) -> None:
        """A shift is no here-document: one in D60firstboot, the script that formats a partition,
        kept the rest of it (570 lines) from the checks."""
        d60 = self.initd / "deferred" / "D60firstboot"
        text = d60.read_text(encoding="utf-8")
        self.assertIn("(_b << _sh)", text)
        write_lf(d60, text + "ls /dev/block/by-name\n")
        self.assertTrue(any("D60firstboot" in m and "by-name" in m for m in self.check()))
        write_lf(d60, text)
        rck = self.initd / "rcK"
        orig = rck.read_text(encoding="utf-8")
        for start in ("x=$((y + ((y - 2) << z)))\n", "cat <<EOF $((1 << y))\n[[ x ]]\n EOF\nEOF\n",
                      "cat <<-EOF\n\t[[ x ]]\n\tEOF\n"):
            with self.subTest(start=start):
                write_lf(rck, orig + start)
                self.assertEqual(self.check(), [])
                write_lf(rck, orig + start + "echo {a,b}\n")
                probs = self.check()
                self.assertEqual(len(probs), 1, probs)
                self.assertIn("brace expansion", probs[0])
        write_lf(rck, orig + "echo '<<EOF'\necho {a,b}\n")
        self.assertTrue(any("here-document EOF never ends" in m for m in self.check()))

    def test_script_outside_the_known_ones(self) -> None:
        """Each of these would be in the image, and rcS runs the S scripts it finds."""
        for rel in ("board/rk3566/common/rootfs-overlay/etc/init.d/S99extra",
                    "board/common/rootfs-overlay-dev/etc/init.d/rcS",
                    "board/common/rootfs-overlay/usr/libexec/thimsy/new-helper"):
            with self.subTest(rel=rel):
                p = self.linux / rel
                p.parent.mkdir(parents=True, exist_ok=True)
                write_lf(p, "#!/bin/sh\nsleep 1\n")
                probs = self.check()
                p.unlink()
                self.assertEqual(len(probs), 1, probs)
                self.assertIn(rel, probs[0])

    def test_overlay_that_replaces_a_sourced_file(self) -> None:
        """The init library, init.conf and inittab have no "#!" line to know them by."""
        for overlay in ("board/rk3566/common/rootfs-overlay", "board/common/rootfs-overlay-dev"):
            for name, text in (("usr/share/thimsy/init/lib.sh", "sleep 5\n"),
                               ("etc/thimsy/init.conf", "sleep 5\n"),
                               ("etc/inittab", "ttyS2::respawn:/bin/sh\n")):
                with self.subTest(overlay=overlay, name=name):
                    p = self.linux / overlay / name
                    p.parent.mkdir(parents=True, exist_ok=True)
                    write_lf(p, text)
                    probs = self.check()
                    p.unlink()
                    self.assertEqual(probs, [f"{overlay}/{name}: replaces {check_rcs.OVERLAY}/{name}"])
        # A file of the same name elsewhere is another file.
        other = self.linux / "board/rk3566/common/rootfs-overlay/usr/share/other/lib.sh"
        other.parent.mkdir(parents=True, exist_ok=True)
        write_lf(other, "sleep 5\n")
        self.assertEqual(self.check(), [])

    def test_card_library_is_checked(self) -> None:
        """The build's own shell (dash) takes "if [[ ... ]]" for a command that failed and goes on
        with the else branch; a [[:space:]] in a pattern is none."""
        card = self.linux / "board/common/post-image.d/lib/card.sh"
        self.assertIn("[[:space:]]", card.read_text(encoding="utf-8"))
        for p in (card, self.linux / "board/rk3566/card.conf"):
            self.append(p, "if [[ -e /x ]]; then :; fi\n")
        probs = self.check()
        self.assertTrue(any("card.sh" in m for m in probs), probs)
        self.assertTrue(any("card.conf" in m for m in probs), probs)

    def test_forbidden_on_sync_path(self) -> None:
        for text in ("sleep 1\n", '"$FSYNC" /x\n', 'flock 9\n', "thimsy_tool NAP sleep\n",
                     'ntpd -p pool.ntp.org &\n', '"$SFDISK" --dump /dev/x\n',
                     "/usr/sbin/wpa_supplicant -B\n", "mkfs.ext4 /dev/x\n", "fsck -p /dev/x\n",
                     "thimsy_persist persist.x 0\n", '"$READFILE" /x\n'):
            with self.subTest(text=text):
                p = self.initd / "S01padd"
                orig = p.read_text(encoding="utf-8")
                self.append(p, text)
                probs = self.check()
                write_lf(p, orig)
                self.assertTrue(any("synchronous rcS path" in m for m in probs), (text, probs))

    def test_forbidden_allowed_off_sync_path_and_by_comment(self) -> None:
        self.append(self.initd / "deferred" / "D40time", "sleep 1\n")
        self.append(self.initd / "S01padd", "sleep 1 # rcs-allow: sleep\n")
        self.assertEqual(self.check(), [])

    def test_builtin_persist_reader_only_on_the_rcs_path(self) -> None:
        """CU-REVIEW-47: thimsy_persist_rcs reads nano's persist.props with shell tests, safe only
        before nano's session runs; a deferred script uses thimsy_persist."""
        self.append(self.initd / "S01padd", "thimsy_persist_rcs persist.x 0\n")
        self.assertEqual(self.check(), [])
        self.append(self.initd / "deferred" / "D40time", "thimsy_persist_rcs persist.x 0\n")
        self.assertTrue(any("thimsy_persist_rcs off the rcS path" in m for m in self.check()))

    def test_family_hook_is_sync(self) -> None:
        hook = next(self.linux.glob("board/*/common/rootfs-overlay/usr/share/thimsy/family/*/hook"))
        self.append(hook, "udevadm settle\n")
        self.assertTrue(any("'udevadm'" in m for m in self.check()))

    def test_order(self) -> None:
        (self.initd / "S03modules").rename(self.initd / "S04modules")
        self.assertTrue(any("S scripts" in m for m in self.check()))

    def test_extra_deferred(self) -> None:
        shutil.copy(str(self.initd / "deferred" / "D40time"),
                    str(self.initd / "deferred" / "D45extra"))
        self.assertTrue(any("D scripts" in m for m in self.check()))

    def test_crlf_shebang_lib_byname(self) -> None:
        p = self.initd / "S02props"
        p.write_bytes(p.read_bytes().replace(b"\n", b"\r\n"))
        self.edit(check_rcs.INITD + "/S01padd", "#!/bin/sh\n", "#!/bin/bash\n")
        self.edit(check_rcs.INITD + "/S03modules", '. "${THIMSY_ROOT:-}/usr/share/thimsy/init/lib.sh"',
                  ": lib")
        self.append(self.initd / "rcK", "ls /dev/block/by-name\n")
        probs = self.check()
        self.assertTrue(any("CR characters" in m for m in probs), probs)
        self.assertTrue(any("#!/bin/sh" in m for m in probs), probs)
        self.assertTrue(any("does not source" in m for m in probs), probs)
        self.assertTrue(any("by-name" in m for m in probs), probs)

    def test_inittab(self) -> None:
        """Exactly the four entries: a shell line would be a root console in a release, a second
        shutdown entry a second rcK, and a session that is not respawned a dead device after a crash."""
        tab = self.linux / check_rcs.INITTAB
        pristine = tab.read_text(encoding="utf-8")
        for bad in (pristine.replace("::sysinit:/etc/init.d/rcS", "::sysinit:/etc/init.d/other"),
                    pristine.replace("::respawn:/usr/libexec", "::once:/usr/libexec"),
                    pristine.replace("::shutdown:/etc/init.d/rcK\n", ""),
                    pristine + "::shutdown:/sbin/swapoff -a\n",
                    pristine.replace("\n", "\r\n"),
                    pristine + "ttyS2::respawn:/bin/sh\n"):
            with self.subTest(bad=bad[-60:]):
                self.assertNotEqual(bad, pristine)
                write_lf(tab, bad)
                self.assertTrue(any("inittab: entries" in m for m in self.check()))

    @unittest.skipIf(GIT is None, "git not found")
    def test_executable_bit_in_index(self) -> None:
        def git(*a: str) -> None:
            subprocess.run([GIT, "-C", str(self.linux)] + list(a), check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        git("init", "-q")
        git("config", "core.autocrlf", "false")
        git("add", "-A")
        roles = check_rcs.scripts(self.linux)
        exes = [p.relative_to(self.linux).as_posix()
                for p in check_rcs.executables(self.linux, roles)]
        git("update-index", "--chmod=+x", *exes)
        self.assertEqual(self.check(git=True), [])
        git("update-index", "--chmod=-x", check_rcs.INITD + "/deferred/D60firstboot")
        probs = self.check(git=True)
        self.assertTrue(any("D60firstboot: mode 100644" in m for m in probs), probs)


# --- S00base ----------------------------------------------------------------------

@needs_sh
@needs_links
class TestS00Base(WorldCase):
    def setUp(self) -> None:
        super().setUp()
        self.w.standard()

    def ext4_mounts(self) -> List[List[str]]:
        return [c["args"] for c in self.w.calls()
                if c["tool"] == "mount" and c["args"][:2] == ["-t", "ext4"]]

    def home_chowns(self) -> List[List[str]]:
        """bind_home's chowns (0:0); run_dirs and nano_owner give group or owner 1000."""
        return [c["args"] for c in self.w.calls() if c["tool"] == "chown" and c["args"][0] == "0:0"]

    def bootdisk(self) -> Dict[str, str]:
        out = {}
        for line in self.w.read("run/thimsy/bootdisk").splitlines():
            k, _, v = line.partition("=")
            out[k] = v
        return out

    def test_mounted_root_picks_boot_card_data_only(self) -> None:
        self.w.cmdline("console=ttyS2 root=PARTUUID=11111111-0000-4000-8000-000000000003 rootwait")
        self.w.mounted_root("179:19")  # mmcblk1p3
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.ext4_mounts(),
                         [["-t", "ext4", "-o", "noatime,nosuid,nodev,resuid=1000", "/dev/mmcblk1p4", "/storage"]])
        self.assertNoCallMentions("mmcblk0", "mmcblk2")
        bd = self.bootdisk()
        self.assertEqual((bd["BOOT_DISK"], bd["ROOT_PART"], bd["DATA_PART"], bd["BOOT_HOW"],
                          bd["BOOT_EMMC"]), ("mmcblk1", "mmcblk1p3", "mmcblk1p4", "mountinfo", "0"))

    def read_ahead_fake(self) -> None:
        # It runs beside the scripts, so it notes its arguments outside the calls' order.
        write_lf(self.w.bin / "thimsy-readahead", '#!/bin/sh\nprintf "%s\\n" "$@" > "$THIMSY_ROOT/ra.new"\n'
                 'mv "$THIMSY_ROOT/ra.new" "$THIMSY_ROOT/ra"\n')
        os.chmod(str(self.w.bin / "thimsy-readahead"), 0o755)

    def test_the_read_ahead_starts_before_anything_else(self) -> None:
        # BOOT-1500: with the card's own list, until the menu shows, and in the background.
        self.read_ahead_fake()
        self.w.write("usr/share/thimsy/readahead.list", "0 0 /usr/bin/thimsy-nano\n")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        for _ in range(100):
            if (self.w.root / "ra").exists():
                break
            time.sleep(0.05)
        root = posix(self.w.root)
        self.assertEqual(self.w.read("ra").splitlines(),
                         ["--root", root, "--until", root + "/run/thimsy/props/sys.thimsy.nano.menu_shown",
                          "--report", root + "/run/thimsy/boot", root + "/usr/share/thimsy/readahead.list"])
        script = (self.w.root / INITD / "S00base").read_text(encoding="utf-8")
        steps = [x.split("#")[0].strip() for x in script.partition("\nstart)\n")[2].splitlines()]
        self.assertEqual(steps[:2], ["read_ahead", "mount_base"])

    def test_a_card_without_the_read_ahead_starts_as_before(self) -> None:
        self.read_ahead_fake()
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")     # no list
        self.assertFalse((self.w.root / "ra").exists())
        self.assertTrue((self.w.root / "run/thimsy/boot/s00-done").exists())
        self.w.reboot()
        (self.w.bin / "thimsy-readahead").unlink()  # a list, and no program
        self.w.write("usr/share/thimsy/readahead.list", "0 0 /usr/bin/thimsy-nano\n")
        r = self.w.run(INITD + "/S00base", "start")
        self.assertEqual(r.stderr, b"")
        self.assertTrue((self.w.root / "run/thimsy/boot/s00-done").exists())

    def test_the_start_has_the_quick_rcu(self) -> None:
        # BOOT-1500: on from S00base (the session's boot_end_test has its end), and a kernel without it.
        self.w.mounted_root("179:19")
        self.w.write("sys/kernel/rcu_expedited", "0\n")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.w.read("sys/kernel/rcu_expedited"), "1\n")
        self.w.reboot()
        (self.w.root / "sys/kernel/rcu_expedited").unlink()
        r = self.w.run(INITD + "/S00base", "start")
        self.assertEqual(r.stderr, b"")
        self.assertFalse((self.w.root / "sys/kernel/rcu_expedited").exists())

    def test_base_mounts(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        targets = [c["args"][-1] for c in self.w.calls() if c["tool"] == "mount"]
        for t in ("/run", "/tmp", "/dev/shm", "/dev/pts", "/storage"):
            self.assertIn(t, targets)
        for t in ("/proc", "/sys", "/dev"):  # already there
            self.assertNotIn(t, targets)
        options = {c["args"][-1]: c["args"][c["args"].index("-o") + 1].split(",")
                   for c in self.w.calls() if c["tool"] == "mount" and "-o" in c["args"]}
        for t in ("/run", "/tmp", "/dev/shm"):  # nano writes there
            self.assertLessEqual({"nosuid", "nodev"}, set(options[t]), t)
        self.assertLessEqual({"nosuid", "noexec"}, set(options["/dev/pts"]))
        for d in ("run/thimsy/props/ro", "run/thimsy/log", "run/thimsy/boot"):
            self.assertTrue((self.w.root / d).is_dir(), d)
        self.assertTrue((self.w.root / "run/thimsy/boot/s00-done").exists())

    @needs_links
    def test_dev_fd_and_the_standard_streams(self) -> None:
        """devtmpfs has none of the four links, and bash's <(...) and >(...) open /dev/fd/N."""
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        for name, to in (("fd", "/proc/self/fd"), ("stdin", "/proc/self/fd/0"),
                         ("stdout", "/proc/self/fd/1"), ("stderr", "/proc/self/fd/2")):
            self.assertEqual(os.readlink(str(self.w.root / "dev" / name)), to)

    # Review fix for #58 to #60. Root's scripts write through these names after Nano runs, and
    # nano may write /run/thimsy (1775) and /tmp: they are made here, as root's, so the sticky bit
    # keeps nano from putting a link or a folder of its own under the name first.
    def test_names_root_writes_later_are_made_before_nano_runs(self) -> None:
        self.w.mounted_root("179:19")
        (self.w.root / "tmp").mkdir(exist_ok=True)
        os.symlink("../run/resolv.conf", str(self.w.root / "etc/resolv.conf"))
        self.w.run(INITD + "/S00base", "start")
        for d, mode in (("run/thimsy/net", 0o755), ("tmp/dbus", 0o755), ("run/thimsy/ssh", 0o700)):
            self.assertTrue((self.w.root / d).is_dir(), d)
            self.assertEqual((self.w.root / d).stat().st_mode & 0o7777, mode, d)
        # D50ssh's lock, which it opens with O_CREAT as root
        self.assertTrue((self.w.root / "run/thimsy/ssh.lock").is_file())
        self.assertIn("LOCK=$R/run/thimsy/ssh.lock", (self.w.root / INITD / "deferred/D50ssh").read_text())
        self.assertIn("RUN_DIR=$R/run/thimsy/ssh\n", (self.w.root / INITD / "deferred/D50ssh").read_text())
        # /etc/resolv.conf's file (30-permissions.sh's link), which wpa-action writes through
        self.assertEqual(self.w.read("run/resolv.conf"), "")
        chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
        for c in chown:
            for a in c[1:]:
                self.assertFalse(a.startswith(("/run/thimsy/net", "/run/thimsy/ssh", "/tmp"))
                                 or a == "/run/thimsy/ssh.lock", c)

    # CU-REVIEW-48 (what CU-REVIEW-2 left): root's names in the config folder are made before Nano
    # runs, as wifi/, bluetooth/, root/ and ssh/ (0700) and firmware-check (0644, empty until
    # D62fwcheck writes it; Nano reads it there). The names root makes again beside Nano
    # (asound.state, firmware-check.tmp/.key) live in root/, where nano can make no
    # name, so they are not made here. A name that is not root's own folder or file (a link, a
    # FIFO, a file where a folder belongs) is removed and made again, and what a link named is
    # not touched; root contents are kept, with modes set again. A folder or file of nano's own
    # is removed the same way on a device; here one user owns everything, so that case cannot be
    # told from root's (as with own_dir).
    @needs_links
    def test_roots_config_names_are_made_before_nano_runs(self) -> None:
        if not hasattr(os, "mkfifo"):
            self.skipTest("no FIFOs here")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = self.w.root / "storage/.config/thimsy"
        for d in ("wifi", "bluetooth", "root", "ssh"):
            self.assertTrue((cfg / d).is_dir() and not (cfg / d).is_symlink(), d)
            self.assertEqual((cfg / d).stat().st_mode & 0o7777, 0o700, d)
        self.assertTrue((cfg / "firmware-check").is_file()
                        and not (cfg / "firmware-check").is_symlink())
        self.assertEqual((cfg / "firmware-check").stat().st_mode & 0o7777, 0o644)
        self.assertEqual((cfg / "firmware-check").read_bytes(), b"")
        for f in ("swapfile", "swapfile.mb", "asound.state", "firmware-check.key",
                  "root/swapfile", "root/asound.state", "root/firmware-check.key"):
            self.assertFalse((cfg / f).exists(), f)
        # Contents root kept there survive the next boot; the modes are set again.
        self.w.write("storage/.config/thimsy/firmware-check", "ok\n")
        self.w.write("storage/.config/thimsy/wifi/wpa_supplicant.conf", "network={}\n")
        self.w.write("storage/.config/thimsy/bluetooth/pairing", "keys\n")
        self.w.write("storage/.config/thimsy/root/asound.state", "state\n")
        self.w.write("storage/.config/thimsy/ssh/root.hash", "hash\n")
        for p in ("wifi", "bluetooth", "root", "ssh", "firmware-check"):
            os.chmod(str(cfg / p), 0o777)
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual((cfg / "firmware-check").read_text(encoding="utf-8"), "ok\n")
        self.assertEqual((cfg / "wifi/wpa_supplicant.conf").read_text(encoding="utf-8"),
                         "network={}\n")
        self.assertEqual((cfg / "bluetooth/pairing").read_text(encoding="utf-8"), "keys\n")
        self.assertEqual((cfg / "root/asound.state").read_text(encoding="utf-8"), "state\n")
        self.assertEqual((cfg / "ssh/root.hash").read_text(encoding="utf-8"), "hash\n")
        for p, mode in (("wifi", 0o700), ("bluetooth", 0o700), ("root", 0o700),
                        ("ssh", 0o700), ("firmware-check", 0o644)):
            self.assertEqual((cfg / p).stat().st_mode & 0o7777, mode, p)
        # Names nano could have put there first: each is removed and made again, and the file a
        # link names keeps its contents and mode.
        victim = self.w.root / "victim"
        write_lf(victim, "keep\n")
        os.chmod(str(victim), 0o600)
        elsewhere = self.w.root / "elsewhere"
        elsewhere.mkdir()
        shutil.rmtree(str(cfg / "wifi"))
        os.symlink(str(elsewhere), str(cfg / "wifi"))
        shutil.rmtree(str(cfg / "bluetooth"))
        write_lf(cfg / "bluetooth", "a file, not the pairings' folder\n")
        shutil.rmtree(str(cfg / "root"))
        os.symlink(str(elsewhere), str(cfg / "root"))
        shutil.rmtree(str(cfg / "ssh"))
        os.mkfifo(str(cfg / "ssh"), 0o600)
        (cfg / "firmware-check").unlink()
        os.mkfifo(str(cfg / "firmware-check"), 0o600)
        self.w.reboot()
        self.w.write("dev/kmsg", "")
        self.w.run(INITD + "/S00base", "start")        # a blocked open of a FIFO would time out
        for d in ("wifi", "bluetooth", "root", "ssh"):
            self.assertTrue((cfg / d).is_dir() and not (cfg / d).is_symlink(), d)
            self.assertEqual((cfg / d).stat().st_mode & 0o7777, 0o700, d)
            self.assertEqual(list((cfg / d).iterdir()), [], d)
        self.assertTrue((cfg / "firmware-check").is_file()
                        and not (cfg / "firmware-check").is_symlink())
        self.assertEqual((cfg / "firmware-check").read_bytes(), b"")
        self.assertEqual(victim.read_text(encoding="utf-8"), "keep\n")
        self.assertEqual(victim.stat().st_mode & 0o777, 0o600)
        self.assertEqual(list(elsewhere.iterdir()), [])
        for name in ("wifi", "bluetooth", "root", "ssh", "firmware-check"):
            self.assertIn("/storage/.config/thimsy/%s is not root's own" % name,
                          self.w.read("dev/kmsg"), name)
        # The names root's scripts used in the config folder before root/ (old_names) are
        # removed before Nano runs, whatever is under them: a folder with a file in it (which
        # a script running beside Nano would only warn about), a hard link nano planted to the last
        # boot's persist.lock (root:nano 0660; persist_files makes the lock new, so only the
        # planted name and the victim's keep that inode) and a FIFO. The planted names go, the
        # inode they named keeps its contents, and the new lock is untouched. The network list
        # an earlier image kept there stays, unused (D30net seeds a new one in wifi/).
        (cfg / "swapfile" / "inside").mkdir(parents=True)
        write_lf(cfg / "swapfile" / "inside" / "file", "x\n")
        old_lock = self.w.root / "old-lock"
        write_lf(cfg / "persist.lock", "lock\n")
        os.link(str(cfg / "persist.lock"), str(cfg / "firmware-check.key"))
        os.link(str(cfg / "persist.lock"), str(old_lock))
        os.mkfifo(str(cfg / "asound.state.new"), 0o600)
        write_lf(cfg / "swapfile.mb", "128\n")
        write_lf(cfg / "wpa_supplicant.conf", "network={}\n")
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        for name in ("swapfile", "swapfile.mb", "firmware-check.key", "asound.state.new"):
            self.assertFalse(os.path.lexists(str(cfg / name)), name)
            self.assertIn("/storage/.config/thimsy/%s: an earlier image's name, removed" % name,
                          self.w.boot_log(), name)
        self.assertEqual(old_lock.read_text(encoding="utf-8"), "lock\n")
        self.assertEqual(old_lock.stat().st_nlink, 1)
        self.assertTrue((cfg / "persist.lock").is_file())
        self.assertEqual((cfg / "persist.lock").read_bytes(), b"")
        self.assertEqual((cfg / "persist.lock").stat().st_nlink, 1)
        self.assertEqual((cfg / "wpa_supplicant.conf").read_text(encoding="utf-8"), "network={}\n")

    def test_a_resolv_conf_that_is_a_file_is_left_alone(self) -> None:
        self.w.mounted_root("179:19")
        self.w.write("etc/resolv.conf", "nameserver 192.0.2.1\n")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.w.read("etc/resolv.conf"), "nameserver 192.0.2.1\n")

    # Review fix for #58 to #60 (C2). The log folder stays root's, and the logs Nano's user opens by
    # name are nano's files in it: Nano's ring (log.cpp opens nano.log again and cuts it back) and
    # the stage's game.log, overlay.log and rescue.log (Stage.cpp; the stage runs as nano).
    def test_nanos_logs_are_nanos_files_in_nanos_log_folder(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        log = self.w.root / "run/thimsy/log"
        self.assertEqual(log.stat().st_mode & 0o7777, 0o755)
        names = ["nano.log", "game.log", "overlay.log", "rescue.log"]
        nano_log = log / "nano"  # Nano's own folder, so its ring can rename (nano.log.1)
        self.assertTrue(nano_log.is_dir())
        self.assertEqual(nano_log.stat().st_mode & 0o7777, 0o700)
        # The files in it are thimsy-session's to make and give (giveFileIn,
        # on a descriptor), never S00base's by name: in nano's folder a
        # planted hard link to a root file would pass [ -f ] and a chown -h
        # would hand that file to nano (review).
        for n in names:
            self.assertFalse((nano_log / n).exists(), n)
        chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
        self.assertIn(["1000:1000", "/run/thimsy/log/nano"], chown)
        for c in chown:
            for a in c:
                self.assertFalse(a.startswith("/run/thimsy/log/nano/"), c)
        for c in chown:   # the folder itself, and root's logs in it, are never given away
            self.assertNotIn("/run/thimsy/log", c)
            self.assertNotIn("/run/thimsy/log/boot.log", c)
        stage = (LINUX / "src/thimsy-stage/src/Stage.cpp").read_text(encoding="utf-8")
        for n in names[1:]:
            self.assertIn('opts_.logDir + "/%s"' % n, stage)
        self.assertIn('std::string logDir = "/run/thimsy/log/nano";',
                      (LINUX / "src/thimsy-stage/src/Stage.h").read_text(encoding="utf-8"))
        self.assertIn('kLogFile = "/run/thimsy/log/nano/nano.log";',
                      (LINUX.parent / "nano/platform/linux/main_linux.cpp").read_text(encoding="utf-8"))

    # A rerun after Nano ran: names inside nano's log folder can be planted ones, a hard link
    # to a root file among them. S00base touches none of them (the session's giveFileIn drops
    # and remakes them on a descriptor): no chown by name in that folder, ever (review).
    def test_nanos_logs_leave_planted_names_to_the_session_on_a_rerun(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        nano_log = self.w.root / "run/thimsy/log/nano"
        victim = self.w.root / "victim"
        victim.write_text("root's\n", encoding="utf-8")
        (nano_log / "nano.log").symlink_to(victim)
        os.mkfifo(nano_log / "game.log")
        os.link(victim, nano_log / "rescue.log")
        calls_before = len(self.w.calls())
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(victim.read_text(encoding="utf-8"), "root's\n")
        for c in self.w.calls()[calls_before:]:
            for a in c["args"]:
                self.assertFalse(a.startswith("/run/thimsy/log/nano/"), c)

    # wbuf-6 (DECISIONS.md CU-W40-D8-5): the write buffer's idle size, nano-144's post-fs-data
    # values, which are NanoWriteBufferCap.h's kIdleCap and half of it.
    def test_write_buffer_is_set_before_storage(self) -> None:
        self.w.mounted_root("179:19")
        for f in ("dirty_bytes", "dirty_background_bytes"):
            self.w.write("proc/sys/vm/" + f, "0\n")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.w.read("proc/sys/vm/dirty_bytes"), "33554432")
        self.assertEqual(self.w.read("proc/sys/vm/dirty_background_bytes"), "16777216")
        header = (LINUX.parent / "nano/NanoWriteBufferCap.h").read_text()
        self.assertIn("constexpr int64_t kIdleCap = 32 * kMiB;", header)
        rc = (LINUX.parent / "nano/gammaos-nano.rc").read_text()
        self.assertIn("on post-fs-data\n    write /proc/sys/vm/dirty_bytes 33554432\n"
                      "    write /proc/sys/vm/dirty_background_bytes 16777216\n", rc)

    def test_no_write_buffer_files_is_a_warning(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertIn("the write buffer stays the kernel's", self.w.boot_log())
        self.assertTrue((self.w.root / "run/thimsy/boot/s00-done").exists())

    # CHARGE-SCREEN (DECISIONS.md CU-CHARGE-SCREEN-2): boot.cmd's thimsy.boot_reason=charger becomes
    # the run key the session's Charge module reads, with no newline (the store's own form).
    def test_charger_boot_reason_is_recorded(self) -> None:
        self.w.cmdline("console=ttyS2 root=PARTUUID=11111111-0000-4000-8000-000000000003 "
                       "thimsy.boot_reason=charger")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.w.read("run/thimsy/props/sys.thimsy.boot.reason"), "charger")
        self.assertIn("boot reason charger", self.w.boot_log())

    def test_no_boot_reason_records_nothing(self) -> None:
        self.w.cmdline("console=ttyS2 rootwait")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertFalse((self.w.root / "run/thimsy/props/sys.thimsy.boot.reason").exists())
        self.assertNotIn("boot reason", self.w.boot_log())

    def test_unknown_boot_reason_is_ignored(self) -> None:
        self.w.cmdline("console=ttyS2 thimsy.boot_reason=alarm")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertFalse((self.w.root / "run/thimsy/props/sys.thimsy.boot.reason").exists())
        self.assertIn("unknown boot reason 'alarm': ignored", self.w.boot_log())

    # CU-ONE-COPY: the boot image's mark of its kernel against the system's card-layout. A difference is said
    # in both logs and stops nothing.
    def test_the_boot_image_s_kernel_is_the_system_s(self) -> None:
        def start(word: str, layout: Optional[str]) -> Tuple[str, str]:
            self.w.cmdline("console=ttyS2 " + word)
            self.w.mounted_root("179:19")
            self.w.write("dev/kmsg", "")
            path = self.w.root / "usr/share/thimsy/card-layout"
            if layout is None:
                path.unlink(missing_ok=True)
            else:
                self.w.write("usr/share/thimsy/card-layout", layout)
            self.w.run(INITD + "/S00base", "start")
            return self.w.read("dev/kmsg"), self.w.boot_log()

        system = "layout=rk3566-1\nkernel=7.3.5-aaaa\n"
        for word, layout in (("thimsy.kernel=7.3.5-aaaa", system), ("", system), ("thimsy.kernel=7.3.5-aaaa", None),
                             ("thimsy.kernel=7.3.5-aaaa", "layout=rk3566-1\n")):
            with self.subTest(word=word, layout=layout):
                for log in start(word, layout):
                    self.assertNotIn("is not this system's", log)
        for log in start("thimsy.kernel=7.3.5-bbbb", system):
            self.assertIn("the boot image's kernel (7.3.5-bbbb) is not this system's (7.3.5-aaaa)", log)
        self.assertTrue((self.w.root / "run/thimsy/boot/s00-done").exists())

    def test_already_mounted_not_remounted(self) -> None:
        self.w.mounted_root("179:19")
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\ntmpfs /run tmpfs rw 0 0\n"
                     "/dev/mmcblk1p4 /storage ext4 rw 0 0\n"
                     "/dev/mmcblk1p4 /root ext4 rw 0 0\n")
        self.w.run(INITD + "/S00base", "start")
        targets = [c["args"][-1] for c in self.w.calls() if c["tool"] == "mount"]
        self.assertNotIn("/run", targets)
        self.assertNotIn("/storage", targets)
        self.assertNotIn("/root", targets)

    def binds(self) -> List[List[str]]:
        """bind_home's binds (run_dirs' props/ro bind onto itself left out)."""
        return [c["args"] for c in self.w.calls() if c["tool"] == "mount" and "--bind" in c["args"]
                and c["args"][-1] != "/run/thimsy/props/ro"]

    def build_type(self, typ: str) -> None:
        self.w.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=%s\n" % typ)

    def test_root_home_bound_from_storage(self) -> None:
        self.build_type("dev")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        binds = self.binds()
        self.assertEqual(len(binds), 1, binds)
        self.assertEqual(binds[0][-1], "/root")
        # the data partition (ext4, mounted at /storage), never the games exFAT
        self.assertEqual(binds[0][-2], "/storage/.config/thimsy/home/root")
        seq = [c["args"][-1] for c in self.w.calls() if c["tool"] == "mount"]
        self.assertLess(seq.index("/storage"), seq.index("/root"))
        chown = self.home_chowns()
        self.assertEqual(chown, [["0:0", "/storage/.config/thimsy/home/root",
                                  "/storage/.config/thimsy/home/root/.ssh"]])

    def test_root_home_modes_every_boot(self) -> None:
        """gfix2: dropbear refuses keys others can write; the modes are set at every boot."""
        self.build_type("dev")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        home = self.w.root / "storage/.config/thimsy/home/root"
        keys = home / ".ssh" / "authorized_keys"
        keys.write_text("ssh-ed25519 AAAA test\n", encoding="utf-8")
        os.chmod(str(keys), 0o666)
        os.chmod(str(home / ".ssh"), 0o777)
        os.chmod(str(home), 0o755)
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(len(self.binds()), 1)
        self.assertEqual(home.stat().st_mode & 0o777, 0o700)
        self.assertEqual((home / ".ssh").stat().st_mode & 0o777, 0o700)
        self.assertEqual(keys.stat().st_mode & 0o777, 0o600)
        chown = self.home_chowns()
        self.assertEqual(chown[0][-1], "/storage/.config/thimsy/home/root/.ssh/authorized_keys")

    # OA-27 (nonroot_nano_plan.md 4.2): /run/thimsy and the store's run dir for group nano, and the
    # protected_* switches against files nano plants in them.
    def test_run_dirs_for_group_nano(self) -> None:
        self.w.mounted_root("179:19")
        for f in ("protected_regular", "protected_fifos", "protected_symlinks", "protected_hardlinks"):
            self.w.write("proc/sys/fs/" + f, "0\n")
        self.w.write("proc/sys/kernel/io_uring_disabled", "0\n")
        self.w.run(INITD + "/S00base", "start")
        chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
        self.assertIn(["0:1000", "/run/thimsy", "/run/thimsy/props"], chown)
        self.assertEqual((self.w.root / "run/thimsy").stat().st_mode & 0o7777, 0o1775)
        self.assertEqual((self.w.root / "run/thimsy/props").stat().st_mode & 0o7777, 0o2770)
        self.assertEqual((self.w.root / "run/thimsy/props/ro").stat().st_mode & 0o7777, 0o755)
        self.assertIn(["1000:1000", "/run/thimsy/update"], chown)
        self.assertEqual((self.w.root / "run/thimsy/update").stat().st_mode & 0o7777, 0o700)
        # The settings a game reads (ROOT-ORDERS-3): root's, never given away.
        self.assertEqual((self.w.root / "run/thimsy/game").stat().st_mode & 0o7777, 0o755)
        self.assertFalse([c for c in chown if "/run/thimsy/game" in c])
        # Nano's keyboard bridge for SDL games (CU-KEYBOARD-4): a game and an app write there too,
        # through group library, and nobody else (ROOT-ORDERS-4).
        self.assertIn(["1000:1003", "/run/thimsy/osk"], chown)
        self.assertEqual((self.w.root / "run/thimsy/osk").stat().st_mode & 0o7777, 0o2770)
        for f in ("protected_regular", "protected_fifos"):
            self.assertEqual(self.w.read("proc/sys/fs/" + f), "2")
        # The kernel leaves these two off; nothing else in the image turns them on.
        for f in ("protected_symlinks", "protected_hardlinks"):
            self.assertEqual(self.w.read("proc/sys/fs/" + f), "1")
        # CU-KERNEL-CLEAN-2: only for programs with CAP_SYS_ADMIN; 2 would take it from root's too.
        self.assertEqual(self.w.read("proc/sys/kernel/io_uring_disabled"), "1")

    def test_a_kernel_without_io_uring_is_no_message(self) -> None:
        self.w.mounted_root("179:19")
        r = self.w.run(INITD + "/S00base", "start")
        self.assertNotIn(b"io_uring", r.stdout + r.stderr + self.w.boot_log().encode())
        self.assertFalse((self.w.root / "proc/sys/kernel/io_uring_disabled").exists())

    # Review C1: what a game writes as nano with HOME=/storage, in nano_owner's order. /storage
    # and /storage/.config are root's, so these are made by first_boot_tree and given to nano.
    GAME_TREES = ["/storage/.config/ppsspp", "/storage/.config/scummvm",
                  "/storage/.config/flycast", "/storage/.config/mupen64plus", "/storage/.config/yabasanshiro2",
                  "/storage/.config/seedlessds",
                  "/storage/.local", "/storage/.cache", "/storage/ports"]

    def owned_trees(self) -> List[str]:
        """The paths of nano_owner's one recursive chown."""
        rh = [c["args"] for c in self.w.calls() if c["tool"] == "chown" and c["args"][0] == "-Rh"]
        self.assertEqual(len(rh), 1, rh)
        self.assertEqual(rh[0][1], "1000:1000")
        return rh[0][2:]

    def test_game_folders_are_made_and_given_to_nano(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        owned = self.owned_trees()
        for d in self.GAME_TREES + ["/storage/.local/share"]:
            self.assertTrue((self.w.root / d.lstrip("/")).is_dir(), d)
        for d in self.GAME_TREES:
            self.assertIn(d, owned)
        # /storage and /storage/.config stay root's: never in the list themselves.
        self.assertNotIn("/storage", owned)
        self.assertNotIn("/storage/.config", owned)

    def test_every_folder_a_definition_names_is_in_a_tree_of_nanos(self) -> None:
        """Each /storage path mods/emulators/*.json names for a Linux launch with HOME=/storage
        (its config home and file, its folders, its BIOS folders), XDG's data and cache homes
        under that HOME, and PortMaster's folder, are inside a tree S00base made and gave to
        nano: a game, as nano, can make the rest itself."""
        defs = LINUX.parent / "mods" / "emulators"
        if not defs.is_dir():
            self.skipTest("mods/emulators is not in this tree")
        wanted: Dict[str, str] = {}
        for f in sorted(defs.glob("*.json")):
            d = json.loads(f.read_text(encoding="utf-8"))
            launches = (d.get("launch") or {}).get("linux") or []
            homes = {(l.get("env") or {}).get("HOME") for l in launches} - {None}
            if not homes:
                continue
            self.assertEqual(homes, {"/storage"}, f.name)
            home = (d.get("config") or {}).get("home", "")
            paths = [home, (d.get("config") or {}).get("main", "")]
            for b in d.get("bios") or []:
                paths += [b.get("dir", ""), b.get("no_card_dir", "")]
            for path in paths:
                path = path.replace("{home}", home)
                if path.startswith("/storage/") and "{" not in path:
                    wanted[path] = f.name
        self.assertIn("/storage/.config/ppsspp", wanted)          # the definitions were read
        wanted["/storage/.local/share"] = "XDG_DATA_HOME under HOME=/storage"
        wanted["/storage/.cache"] = "XDG_CACHE_HOME under HOME=/storage"
        wanted["/storage/.cache/thimsy/shaders"] = "thimsy-shaderc's cache (review C4)"
        mk = (LINUX / "package/thimsy-portmaster/thimsy-portmaster.mk").read_text(encoding="utf-8")
        self.assertIn("ln -sfn /storage/ports $(TARGET_DIR)/roms/ports", mk)
        wanted["/storage/ports/PortMaster"] = "thimsy-portmaster (/roms/ports)"
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        owned = self.owned_trees()
        for path, why in sorted(wanted.items()):
            with self.subTest(path=path, why=why):
                tree = [t for t in owned if path == t or path.startswith(t + "/")]
                self.assertTrue(tree, "nothing S00base gives to nano holds %s" % path)
                self.assertTrue((self.w.root / tree[0].lstrip("/")).is_dir(), tree[0])

    def test_a_card_of_the_tree_before_gets_the_game_folders_once(self) -> None:
        """A card whose tree and owners are the versions before (.tree-v1, .owner 2): the folders
        are made, a folder a root game left is kept with its files, and all are given to nano."""
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = self.w.root / "storage/.config/thimsy"
        for d in self.GAME_TREES:
            shutil.rmtree(str(self.w.root / d.lstrip("/")))
        self.w.write("storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini", "roots\n")
        (cfg / ".tree-v3").unlink()
        (cfg / ".tree-v1").write_text("", encoding="utf-8")
        (cfg / ".owner").write_text("2\n", encoding="utf-8")
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        owned = self.owned_trees()
        for d in self.GAME_TREES:
            self.assertTrue((self.w.root / d.lstrip("/")).is_dir(), d)
            self.assertIn(d, owned)
        self.assertEqual(self.w.read("storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini"), "roots\n")
        self.assertTrue((cfg / ".tree-v3").exists())
        self.assertFalse((cfg / ".tree-v1").exists())
        self.assertEqual((cfg / ".owner").read_text(encoding="utf-8"), "4\n")
        # Once: the next boot makes and gives nothing.
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertFalse([c for c in self.w.calls() if c["tool"] == "chown" and c["args"][0] == "-Rh"])

    def test_a_card_of_the_tree_v2_gets_seedlessds_once(self) -> None:
        """parity-17: a card from an image before SeedlessDS (.tree-v2, .owner 3) gets
        /storage/.config/seedlessds made and given to nano once, beside the game folders it had;
        Nano's DS layout step and hotkey rules write its shared_prefs as nano."""
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = self.w.root / "storage/.config/thimsy"
        shutil.rmtree(str(self.w.root / "storage/.config/seedlessds"))
        self.w.write("storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini", "kept\n")
        (cfg / ".tree-v3").unlink()
        (cfg / ".tree-v2").write_text("", encoding="utf-8")
        (cfg / ".owner").write_text("3\n", encoding="utf-8")
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertTrue((self.w.root / "storage/.config/seedlessds").is_dir())
        self.assertIn("/storage/.config/seedlessds", self.owned_trees())
        self.assertEqual(self.w.read("storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini"), "kept\n")
        self.assertTrue((cfg / ".tree-v3").exists())
        self.assertFalse((cfg / ".tree-v2").exists())
        self.assertEqual((cfg / ".owner").read_text(encoding="utf-8"), "4\n")
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertFalse([c for c in self.w.calls() if c["tool"] == "chown" and c["args"][0] == "-Rh"])

    def test_a_link_under_a_stamps_name_is_not_written_through(self) -> None:
        """.tree-v3 and .owner are names nano could make on an image that did not have them yet."""
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = self.w.root / "storage/.config/thimsy"
        nowhere = self.w.root / "storage/made-through-the-link"
        (cfg / ".tree-v3").unlink()
        os.symlink(str(nowhere), str(cfg / ".tree-v3"))
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertFalse(nowhere.exists())
        self.assertTrue((cfg / ".tree-v3").is_file() and not (cfg / ".tree-v3").is_symlink())
        victim = self.w.root / "storage/victim"
        write_lf(victim, "keep\n")
        (cfg / ".owner").unlink()
        os.symlink(str(victim), str(cfg / ".owner"))
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(victim.read_text(encoding="utf-8"), "keep\n")
        self.assertEqual((cfg / ".owner").read_text(encoding="utf-8"), "4\n")

    def test_a_tree_finished_at_a_later_boot_is_given_then(self) -> None:
        """A boot that could not make one folder still records the owners' version; the boot that
        finishes the tree gives the trees again, so the late folder is not left root's."""
        self.w.mounted_root("179:19")
        self.w.write("storage/ports", "in the way\n")
        self.w.run(INITD + "/S00base", "start")
        cfg = self.w.root / "storage/.config/thimsy"
        self.assertIn("the /storage tree is incomplete", self.w.read("dev/kmsg"))
        self.assertFalse((cfg / ".tree-v3").exists())
        self.assertEqual((cfg / ".owner").read_text(encoding="utf-8"), "4\n")
        (self.w.root / "storage/ports").unlink()
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertTrue((cfg / ".tree-v3").exists())
        self.assertTrue((self.w.root / "storage/ports").is_dir())
        self.assertIn("/storage/ports", self.owned_trees())
        self.assertEqual((cfg / ".owner").read_text(encoding="utf-8"), "4\n")

    def test_a_game_folder_that_is_a_link_is_not_given(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        ports = self.w.root / "storage/ports"
        os.rmdir(str(ports))
        os.symlink("/root", str(ports))
        (self.w.root / "storage/.config/thimsy/.owner").unlink()
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        owned = self.owned_trees()
        self.assertNotIn("/storage/ports", owned)
        self.assertIn("/storage/.cache", owned)
        self.assertIn("/storage/ports is a link: not given to nano", self.w.read("dev/kmsg"))

    # OA-27: Nano's trees on /storage become nano's once per version; ssh/ and home/ stay root's,
    # and the config folder is root:nano 1770 at every boot.
    def test_nano_owner_once_per_version(self) -> None:
        self.build_type("dev")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = "/storage/.config/thimsy"
        chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
        # Review fix (round 2) for #58: the store's lock is root's with group nano, like the
        # folder, at every boot, and is no longer one of the trees given to nano (this test had
        # it nano's, 0600: root's O_CREAT open of it is refused on a device, see
        # test_the_persist_lock_is_roots_and_made_new_at_every_boot).
        self.assertIn(["-h", "0:1000", cfg, cfg + "/persist.lock"], chown)
        self.assertIn(["-Rh", "1000:1000", cfg + "/data", "/storage/.config/retroarch",
                       cfg + "/persist.props", "/storage/emulated/0",
                       "/storage/thimsy"] + self.GAME_TREES, chown)
        for c in chown:
            if c[0] == "0:0":
                continue   # bind_home's
            for a in c[1:]:
                self.assertFalse(a.startswith(cfg + "/ssh") or a.startswith(cfg + "/home"), c)
        self.assertEqual((self.w.root / cfg.lstrip("/")).stat().st_mode & 0o7777, 0o1770)
        self.assertEqual(self.w.read(cfg.lstrip("/") + "/.owner"), "4\n")
        if os.name != "nt":
            self.assertEqual((self.w.root / cfg.lstrip("/") / "persist.props").stat().st_mode & 0o777, 0o600)
            self.assertEqual((self.w.root / cfg.lstrip("/") / "persist.lock").stat().st_mode & 0o777, 0o660)
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
        self.assertIn(["-h", "0:1000", cfg, cfg + "/persist.lock"], chown)
        self.assertFalse([c for c in chown if c[0] == "-Rh"], chown)

    # Review fix (round 2) for #58 (M1). With fs.protected_regular at 2 the kernel refuses an
    # O_CREAT open, root's too, of a file in a sticky group-writable folder that is neither the
    # folder owner's nor the caller's: the lock was nano's in the config folder (root:nano 1770),
    # so every persist write by root failed on a device. It is root's now, group nano, 0660, and
    # made new at every boot: a lock an earlier image gave to nano, or a link nano left under the
    # name while it could, is gone, and what the link named is not touched.
    @needs_links
    def test_the_persist_lock_is_roots_and_made_new_at_every_boot(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = "/storage/.config/thimsy"
        top = self.w.root / cfg.lstrip("/")
        lock = top / "persist.lock"
        for c in [c["args"] for c in self.w.calls() if c["tool"] == "chown"]:
            if "1000:1000" in c[:2]:
                self.assertNotIn(cfg + "/persist.lock", c, "the lock was given to nano")
        cases = ("an older image's lock", "a link", "a folder")
        for what in cases:
            with self.subTest(what=what):
                victim = self.w.root / "victim"
                write_lf(victim, "keep\n")
                os.chmod(str(victim), 0o600)
                if lock.is_dir() and not lock.is_symlink():
                    shutil.rmtree(str(lock))
                elif os.path.lexists(str(lock)):
                    lock.unlink()
                if what == "a link":
                    os.symlink(str(victim), str(lock))
                elif what == "a folder":
                    (lock / "inside").mkdir(parents=True)
                else:
                    write_lf(lock, "")
                    os.chmod(str(lock), 0o600)
                self.w.clear_calls()
                self.w.reboot()
                self.w.run(INITD + "/S00base", "start")
                self.assertTrue(lock.is_file() and not lock.is_symlink(), what)
                self.assertEqual(lock.stat().st_mode & 0o777, 0o660)
                self.assertEqual(lock.read_bytes(), b"")
                self.assertEqual(victim.read_text(encoding="utf-8"), "keep\n")
                self.assertEqual(victim.stat().st_mode & 0o777, 0o600)
                chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
                self.assertIn(["-h", "0:1000", cfg, cfg + "/persist.lock"], chown)
                self.assertEqual((top / ".owner").read_text(encoding="utf-8"), "4\n")

    # Review fix (round 2) for #58 (P1). persist.props is nano's in a folder nano may write, and
    # root's scripts read it: a FIFO under the name held the open (bind_home's read of the SSH
    # switch, so the boot), and a link had root read another file. S00base removes such a name and
    # makes the file again as nano's; the release build's read of the SSH switch then sees no value.
    @needs_links
    def test_a_persist_file_that_is_a_fifo_or_a_link_is_made_again(self) -> None:
        if not hasattr(os, "mkfifo"):
            self.skipTest("no FIFOs here")
        self.build_type("release")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = "/storage/.config/thimsy"
        props = self.w.root / cfg.lstrip("/") / "persist.props"
        elsewhere = self.w.root / "elsewhere.props"
        for what in ("fifo", "link"):
            with self.subTest(what=what):
                write_lf(elsewhere, "persist.thimsy.ssh.enabled=1\n")
                props.unlink()
                if what == "fifo":
                    os.mkfifo(str(props), 0o600)
                else:
                    os.symlink(str(elsewhere), str(props))
                self.w.clear_calls()
                self.w.reboot()
                self.w.write("dev/kmsg", "")
                self.w.run(INITD + "/S00base", "start")        # a blocked open would time out
                self.assertTrue(props.is_file() and not props.is_symlink(), what)
                self.assertEqual(props.read_bytes(), b"")
                self.assertEqual(props.stat().st_mode & 0o777, 0o600)
                self.assertEqual(elsewhere.read_text(encoding="utf-8"), "persist.thimsy.ssh.enabled=1\n")
                chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
                self.assertIn(["-h", "1000:1000", cfg + "/persist.props"], chown)
                self.assertIn(cfg + "/persist.props is not a regular file", self.w.read("dev/kmsg"))
                # The link's file says SSH is on: it was not read, so /root is not bound.
                self.assertEqual(self.home_chowns(), [])

    # A regular persist.props is left as it is, and one that is nano's is not chowned at a later boot
    # (only root can make one here that is not its own; test_a_persist_file_of_roots... has the other).
    def test_a_regular_persist_file_is_kept(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = "/storage/.config/thimsy"
        self.w.write(cfg.lstrip("/") + "/persist.props", "persist.thimsy.wifi.enabled=1\n")
        nanos = hasattr(os, "geteuid") and os.geteuid() == 0
        if nanos:
            os.chown(str(self.w.root / cfg.lstrip("/") / "persist.props"), 1000, 1000)
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.w.read(cfg.lstrip("/") + "/persist.props"), "persist.thimsy.wifi.enabled=1\n")
        chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
        if nanos:
            self.assertNotIn(["-h", "1000:1000", cfg + "/persist.props"], chown)
        self.assertNotIn("is not a regular file", self.w.read("dev/kmsg"))

    def test_the_android_folder_is_made_again_at_every_boot(self) -> None:
        """Nano starts no game without /storage/emulated/0/Android (isLaunchReady): a card whose
        tree is already made gets it, and so does one it was deleted from; nothing goes through a
        link or over a file."""
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        folder = self.w.root / "storage/emulated/0/Android"
        self.assertTrue(folder.is_dir())
        os.rmdir(str(folder))
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertTrue(folder.is_dir())
        chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
        self.assertIn(["-h", "1000:1000", "/storage/emulated/0/Android"], chown)
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertNotIn(["-h", "1000:1000", "/storage/emulated/0/Android"],
                         [c["args"] for c in self.w.calls() if c["tool"] == "chown"])   # it is there
        os.rmdir(str(folder))
        folder.write_text("a file\n", encoding="utf-8")
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(folder.read_text(encoding="utf-8"), "a file\n")
        self.assertIn("/storage/emulated/0/Android is not made", self.w.read("dev/kmsg"))

    def test_nano_owner_skips_a_link(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        em = self.w.root / "storage/emulated/0"
        os.rmdir(str(em / "Android"))
        os.rmdir(str(em))
        os.symlink("/root", str(em))
        (self.w.root / "storage/.config/thimsy/.owner").unlink()
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        rh = [c["args"] for c in self.w.calls() if c["tool"] == "chown" and c["args"][0] == "-Rh"]
        self.assertEqual(len(rh), 1)
        self.assertNotIn("/storage/emulated/0", rh[0])
        self.assertIn("/storage/emulated/0 is a link: not given to nano", self.w.read("dev/kmsg"))

    # W40-D14c: props/ro is bound onto itself, so nano (group-writable props/, no sticky bit) cannot
    # rename it aside; not again when it already is a mount point.
    def test_props_ro_is_a_mount_point(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        ro = "/run/thimsy/props/ro"
        binds = [c["args"] for c in self.w.calls() if c["tool"] == "mount" and c["args"][:1] == ["--bind"]]
        self.assertIn(["--bind", ro, ro], binds)
        self.assertTrue((self.w.root / ro.lstrip("/")).is_dir())

    # W40-D14b: the config folders Nano writes, where they exist, and the time zone's link itself.
    def test_nano_owner_gives_nanos_config_folders_and_the_zone_link(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = "/storage/.config/thimsy"
        top = self.w.root / cfg.lstrip("/")
        for d in ("net", "hotkeys", "syncthing"):
            (top / d).mkdir(exist_ok=True)
        if os.path.lexists(str(top / "localtime")):
            (top / "localtime").unlink()
        os.symlink("/usr/share/zoneinfo/UTC", str(top / "localtime"))
        (top / ".owner").unlink()
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
        rh = [c for c in chown if c[0] == "-Rh"]
        self.assertEqual(len(rh), 1, chown)
        for d in ("net", "hotkeys", "syncthing"):
            self.assertIn(cfg + "/" + d, rh[0])
        for d in ("nano_bios", "display"):          # not made: skipped
            self.assertNotIn(cfg + "/" + d, rh[0])
        self.assertNotIn(cfg + "/localtime", rh[0])
        self.assertIn(["-h", "1000:1000", cfg + "/localtime"], chown)

    def test_release_without_ssh_keeps_the_empty_root(self) -> None:
        for props in (None, "release"):
            with self.subTest(build_props=props):
                p = self.w.root / "usr/share/thimsy/build.props"
                if props is None:
                    if p.exists():
                        p.unlink()
                else:
                    self.build_type(props)
                self.w.clear_calls()
                self.w.reboot()
                self.w.mounted_root("179:19")
                self.w.run(INITD + "/S00base", "start")
                self.assertEqual(self.binds(), [])
                self.assertEqual(self.home_chowns(), [])
                self.assertIn("SSH off: /root stays", self.w.boot_log())

    def test_release_with_ssh_turned_on_binds(self) -> None:
        self.build_type("release")
        self.w.write("storage/.config/thimsy/persist.props", "persist.thimsy.ssh.enabled=1\n")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual([b[-1] for b in self.binds()], ["/root"])

    def test_release_with_usb_debugging_alone_binds(self) -> None:
        """Parity-14: USB Debugging starts SSH too, so a key-only user can log in over the cable."""
        self.build_type("release")
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.ssh.enabled=0\npersist.thimsy.usb.debug=1\n")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual([b[-1] for b in self.binds()], ["/root"])
        self.w.clear_calls()
        self.w.reboot()
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.ssh.enabled=0\npersist.thimsy.usb.debug=0\n")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.binds(), [])

    def test_root_home_link_is_not_followed(self) -> None:
        self.build_type("dev")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        ssh = self.w.root / "storage/.config/thimsy/home/root/.ssh"
        os.rmdir(str(ssh))
        elsewhere = self.w.root / "storage/emulated/0/keys"
        elsewhere.mkdir(parents=True)
        os.symlink(str(elsewhere), str(ssh))
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.binds(), [])
        self.assertEqual(self.home_chowns(), [])
        self.assertIn("is a link: root's home is not bound", self.w.read("dev/kmsg"))

    def test_partuuid_when_root_is_not_seen(self) -> None:
        self.w.cmdline("root=PARTUUID=11111111-0000-4000-8000-000000000003 ro")
        self.w.mounted_root("0:20")  # not a block partition
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.ext4_mounts()[0][-2], "/dev/mmcblk1p4")
        self.assertEqual(self.bootdisk()["BOOT_HOW"], "partuuid")

    def test_partuuid_case_insensitive(self) -> None:
        self.w.cmdline("root=PARTUUID=11111111-0000-4000-8000-00000000000A ro")
        d = self.w.disk("mmcblk1")
        d["parts"]["3"]["uuid"] = "11111111-0000-4000-8000-00000000000a"
        fake.save_disk(self.w.root, d)
        fake.sync_kernel_view(self.w.root, "mmcblk1")
        self.w.mounted_root(None)
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.ext4_mounts()[0][-2], "/dev/mmcblk1p4")

    def test_root_devname(self) -> None:
        self.w.cmdline("root=/dev/mmcblk2p3 rootfstype=erofs")
        self.w.mounted_root(None)
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.ext4_mounts()[0][-2], "/dev/mmcblk2p4")
        self.assertNoCallMentions("mmcblk0", "mmcblk1")

    def test_cloned_cards_follow_the_mounted_root(self) -> None:
        self.w = World(Path(tempfile.mkdtemp(prefix="test-rcs-clone-")))
        self.addCleanup(shutil.rmtree, str(self.w.tmp), True)
        self.w.standard(clone=True)
        self.w.cmdline("root=PARTUUID=11111111-0000-4000-8000-000000000003")
        self.w.mounted_root("179:35")  # mmcblk2p3: booted from slot 2
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.ext4_mounts(), [["-t", "ext4", "-o", "noatime,nosuid,nodev,resuid=1000",
                                               "/dev/mmcblk2p4", "/storage"]])
        self.assertNoCallMentions("mmcblk0", "mmcblk1")

    def test_cloned_cards_without_mounted_root_guess_nothing(self) -> None:
        self.w = World(Path(tempfile.mkdtemp(prefix="test-rcs-clone-")))
        self.addCleanup(shutil.rmtree, str(self.w.tmp), True)
        self.w.standard(clone=True)
        self.w.cmdline("root=PARTUUID=11111111-0000-4000-8000-000000000003")
        self.w.mounted_root(None)
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.ext4_mounts(), [])
        self.assertIn(["-t", "tmpfs", "-o", "nosuid,nodev,mode=0755", "tmpfs", "/storage"],
                      [c["args"] for c in self.w.calls() if c["tool"] == "mount"])
        self.assertNoCallMentions("mmcblk0", "mmcblk1", "mmcblk2")

    def test_emmc_boot_disk_is_not_used(self) -> None:
        self.w.cmdline("root=PARTUUID=eeeeeeee-0000-4000-8000-000000000004")
        self.w.mounted_root("179:4")  # mmcblk0p4 on the eMMC
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.ext4_mounts(), [])
        self.assertNoCallMentions("mmcblk0", "mmcblk1", "mmcblk2")
        self.assertEqual(self.bootdisk()["BOOT_EMMC"], "1")
        self.assertIn("eMMC", self.w.read("dev/kmsg"))

    def test_failed_mount_checks_then_falls_back(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start", env={"THIMSY_FAKE_FAIL": "mount-ext4"})
        seq = []
        for c in self.w.calls():
            if c["tool"] == "e2fsck":
                seq.append("fsck")
            elif c["tool"] == "mount" and c["args"][-1] == "/storage":
                seq.append("mount-" + c["args"][1])
        self.assertEqual(seq, ["mount-ext4", "fsck", "mount-ext4", "mount-tmpfs"])
        self.assertIn(["-p", "/dev/mmcblk1p4"],
                      [c["args"] for c in self.w.calls() if c["tool"] == "e2fsck"])
        self.assertIn("tmpfs", self.w.read("dev/kmsg") + self.w.boot_log())

    # Review 8017031206. The config folder is nano's to write in (sticky), and a read of a FIFO
    # waits for a writer: S00base would never have come back, at this boot and every later one.
    def test_a_stamp_that_is_a_fifo_does_not_hold_the_boot(self) -> None:
        if not hasattr(os, "mkfifo"):
            self.skipTest("no FIFOs here")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = self.w.root / "storage/.config/thimsy"
        for name, text in ((".owner", "4\n"), (".tree-v3", "")):
            with self.subTest(name=name):
                (cfg / name).unlink()
                os.mkfifo(str(cfg / name), 0o644)
                self.w.reboot()
                self.w.run(INITD + "/S00base", "start")        # a blocked open would time out
                self.assertTrue((cfg / name).is_file())
                self.assertEqual((cfg / name).read_text(encoding="utf-8"), text)

    def test_a_link_as_the_tree_stamp_does_not_count(self) -> None:
        """A link to a file that is there is no stamp of root's: the tree is made, not skipped."""
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = self.w.root / "storage/.config/thimsy"
        shutil.rmtree(str(self.w.root / "storage/ports"))
        (cfg / ".tree-v3").unlink()
        os.symlink(str(cfg / ".owner"), str(cfg / ".tree-v3"))
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertTrue((self.w.root / "storage/ports").is_dir())
        self.assertFalse((cfg / ".tree-v3").is_symlink())

    # Review 8017031206. A persist.props root made new (a backup copied back over SSH, a file
    # edited on a PC) is unreadable to Nano, so every setting read its default and none was kept.
    # The test's own user stands for root here: `-O` is true for its files, as for root's.
    def test_a_persist_file_of_roots_is_given_back_to_nano(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = "/storage/.config/thimsy"
        self.w.write(cfg.lstrip("/") + "/persist.props", "persist.thimsy.wifi.enabled=1\n")
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
        self.assertIn(["-h", "1000:1000", cfg + "/persist.props"], chown)
        self.assertEqual(self.w.read(cfg.lstrip("/") + "/persist.props"), "persist.thimsy.wifi.enabled=1\n")

    def test_first_boot_tree(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = self.w.root / "storage/.config/thimsy"
        for d in ("data/system", "data/local/tmp", "data/data", "data/misc", "data/gammaos_ota",
                  "ssh", "home/root/.ssh"):
            self.assertTrue((cfg / d).is_dir(), d)
        for d in ("storage/emulated/0/Android", "storage/.config/retroarch", "storage/thimsy",
                  "storage/.config/ppsspp", "storage/.config/scummvm",
                  "storage/.config/flycast", "storage/.config/mupen64plus",
                  "storage/.config/yabasanshiro2",
                  "storage/.local/share", "storage/.cache", "storage/ports"):
            self.assertTrue((self.w.root / d).is_dir(), d)
        self.assertEqual(os.readlink(str(cfg / "data/user/0")), "../data")
        self.assertEqual(os.readlink(str(cfg / "data/media/0")), "/storage/emulated/0")
        self.assertEqual(os.readlink(str(self.w.root / "storage/self/primary")),
                         "/storage/emulated/0")
        self.assertEqual(os.readlink(str(cfg / "localtime")), "/usr/share/zoneinfo/Etc/UTC")
        self.assertTrue((cfg / ".tree-v3").exists())
        if os.name != "nt":
            self.assertEqual((cfg / "ssh").stat().st_mode & 0o777, 0o700)
            self.assertEqual((cfg / "data/local/tmp").stat().st_mode & 0o7777, 0o1777)

    def test_first_boot_tree_repeats_safely(self) -> None:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = self.w.root / "storage/.config/thimsy"
        # A power cut before the stamp: everything is made again over itself.
        (cfg / ".tree-v3").unlink()
        os.unlink(str(cfg / "data/media/0"))
        (cfg / "data/system/nano_state.txt").write_text("kept\n", encoding="utf-8")
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(os.readlink(str(cfg / "data/media/0")), "/storage/emulated/0")
        self.assertEqual(os.readlink(str(cfg / "data/user/0")), "../data")
        self.assertFalse((cfg / "data/data/0").exists())  # no link made inside the link
        self.assertEqual((cfg / "data/system/nano_state.txt").read_text(encoding="utf-8"), "kept\n")
        self.assertTrue((cfg / ".tree-v3").exists())

    # Review fix (round 2) for the first-boot tree's new stamp (P4). A card an earlier image set
    # up has data and all in it as nano's, so nano can have left a link where one of its folders
    # was; the new stamp makes the tree again, and root followed the link with mkdir, ln and
    # chmod 1777. A folder that is a link, or behind one, is left alone now.
    def upgraded_card(self) -> Path:
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        cfg = self.w.root / "storage/.config/thimsy"
        (cfg / ".tree-v3").unlink()
        (cfg / ".tree-v1").write_text("", encoding="utf-8")
        for d in self.GAME_TREES:
            shutil.rmtree(str(self.w.root / d.lstrip("/")))
        return cfg

    def again(self) -> None:
        self.w.clear_calls()
        self.w.reboot()
        self.w.write("dev/kmsg", "")
        self.w.run(INITD + "/S00base", "start")

    @needs_links
    def test_the_tree_is_not_made_through_a_link_at_local_tmp(self) -> None:
        cfg = self.upgraded_card()
        # ssh/ is root's, 0700: chmod 1777 through the link would open it to nano.
        os.rmdir(str(cfg / "data/local/tmp"))
        os.symlink(str(cfg / "ssh"), str(cfg / "data/local/tmp"))
        self.again()
        self.assertEqual((cfg / "ssh").stat().st_mode & 0o7777, 0o700)
        self.assertTrue((cfg / "data/local/tmp").is_symlink())
        self.assertIn("/storage/.config/thimsy/data/local/tmp is or is behind a link", self.w.read("dev/kmsg"))
        # The rest of the tree is made, and the stamp is written.
        for d in self.GAME_TREES:
            self.assertTrue((self.w.root / d.lstrip("/")).is_dir(), d)
        self.assertTrue((cfg / ".tree-v3").exists())
        self.assertFalse((cfg / ".tree-v1").exists())

    @needs_links
    def test_the_tree_is_not_made_through_a_link_on_the_way(self) -> None:
        cfg = self.upgraded_card()
        elsewhere = self.w.root / "elsewhere"
        elsewhere.mkdir()
        os.chmod(str(elsewhere), 0o700)
        for name in ("local", "user", "media"):
            p = cfg / "data" / name
            for child in list(p.iterdir()):
                if child.is_symlink():
                    child.unlink()
                else:
                    os.rmdir(str(child))
            os.rmdir(str(p))
            os.symlink(str(elsewhere), str(p))
        self.again()
        self.assertEqual(list(elsewhere.iterdir()), [])          # no tmp, no "0" links
        self.assertEqual(elsewhere.stat().st_mode & 0o7777, 0o700)
        log = self.w.read("dev/kmsg")
        for name in ("local", "local/tmp", "user", "media"):
            self.assertIn("/storage/.config/thimsy/data/%s is or is behind a link" % name, log)
        self.assertTrue((cfg / "data/system").is_dir())
        self.assertTrue((cfg / ".tree-v3").exists())

    @needs_links
    def test_the_tree_is_not_made_through_a_link_at_data(self) -> None:
        cfg = self.upgraded_card()
        elsewhere = self.w.root / "elsewhere"
        elsewhere.mkdir()
        shutil.rmtree(str(cfg / "data"))
        os.symlink(str(elsewhere), str(cfg / "data"))
        self.again()
        self.assertEqual(list(elsewhere.iterdir()), [])
        self.assertIn("/storage/.config/thimsy/data is a link: Nano's /data tree is not made",
                      self.w.read("dev/kmsg"))
        for d in self.GAME_TREES:
            self.assertTrue((self.w.root / d.lstrip("/")).is_dir(), d)
        self.assertTrue((cfg / ".tree-v3").exists())
        self.assertNotIn("/storage/.config/thimsy/data", self.owned_trees())

    # the firmware pack (DEVICE-CATALOG.md 6.2) ---------------------------------------
    PARAM = "sys/module/firmware_class/parameters/path"

    def pack(self, device: str = "anbernic-rg-arc-d", pack_device: str = "anbernic-rg-arc-d",
             param: bool = True, folder: bool = True, files: Optional[Dict[str, bytes]] = None,
             packs: Optional[List[str]] = None) -> None:
        write_device_json(self.w, device)
        if folder:
            (self.w.root / "run/thimsy/info/firmware").mkdir(parents=True, exist_ok=True)
            self.w.write("run/thimsy/info/firmware.json", fw_json(pack_device, files or {}, 3, packs))
        if param:
            self.w.write(self.PARAM, "")

    def vfat_mounts(self) -> List[List[str]]:
        return [c["args"] for c in self.w.calls()
                if c["tool"] == "mount" and c["args"][:2] == ["-t", "vfat"]]

    def test_info_mounted_read_only_and_firmware_path_set(self) -> None:
        self.pack()
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.vfat_mounts(), [["-t", "vfat", "-o", "ro,nosuid,nodev,noexec,utf8,shortname=mixed",
                                               "/dev/mmcblk1p5", "/run/thimsy/info"]])
        self.assertEqual(self.w.read(self.PARAM), "/run/thimsy/info/firmware")   # no newline
        self.assertIn("firmware pack: anbernic-rg-arc-d 0.1.0-alpha1 (manifest 3) on mmcblk1p5",
                      self.w.boot_log())
        self.assertNoCallMentions("mmcblk0", "mmcblk2")

    def test_manifest_with_files_and_packs_is_read_right(self) -> None:
        """thimsy_json_str and thimsy_json_num take the first match of a key: format 1 has no
        nested device, release or manifest_version, so files and packs before them change
        nothing."""
        self.pack(files={"rtw88/rtw8821c_fw.bin": b"x", "usb/release.bin": b"y"},
                  packs=["usb-wifi", "release"])
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.w.read(self.PARAM), "/run/thimsy/info/firmware")
        self.assertIn("firmware pack: anbernic-rg-arc-d 0.1.0-alpha1 (manifest 3) on mmcblk1p5",
                      self.w.boot_log())

    def test_no_info_partition_warns_and_boots(self) -> None:
        self.pack()
        d = self.w.disk("mmcblk1")
        del d["parts"]["5"]
        fake.save_disk(self.w.root, d)
        fake.sync_kernel_view(self.w.root, "mmcblk1")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.vfat_mounts(), [])
        self.assertEqual(self.w.read(self.PARAM), "")
        self.assertIn("no partition named info on mmcblk1: no firmware pack", self.w.boot_log())
        self.assertTrue((self.w.root / "run/thimsy/boot/s00-done").exists())

    def test_info_on_another_card_is_ignored(self) -> None:
        """The boot card has no info; the second card's is never mounted."""
        self.pack()
        d = self.w.disk("mmcblk1")
        del d["parts"]["5"]
        fake.save_disk(self.w.root, d)
        fake.sync_kernel_view(self.w.root, "mmcblk1")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.vfat_mounts(), [])
        self.assertNoCallMentions("mmcblk2", "mmcblk0")

    def test_pack_for_another_device_is_not_used(self) -> None:
        self.pack(pack_device="anbernic-rg-arc-s")
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(len(self.vfat_mounts()), 1)
        self.assertEqual(self.w.read(self.PARAM), "")
        self.assertIn("the firmware pack is for anbernic-rg-arc-s, not anbernic-rg-arc-d: not used",
                      self.w.boot_log())

    def test_failed_info_mount_or_no_loader_path_warns_and_boots(self) -> None:
        self.pack()
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start", env={"THIMSY_FAKE_FAIL": "mount-vfat"})
        self.assertIn("mounting mmcblk1p5 failed: no firmware pack", self.w.boot_log())
        self.assertEqual(self.w.read(self.PARAM), "")
        self.w.reboot()
        self.pack(param=False)
        (self.w.root / self.PARAM).unlink()
        self.w.run(INITD + "/S00base", "start")
        self.assertIn("the kernel has no firmware_class.path", self.w.boot_log())

    def test_info_without_firmware_folder_is_no_pack(self) -> None:
        self.pack(folder=False)
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(len(self.vfat_mounts()), 1)
        self.assertEqual(self.w.read(self.PARAM), "")
        self.assertIn("mmcblk1p5 has no firmware folder", self.w.boot_log())

    def test_firmware_folder_without_manifest_is_no_pack(self) -> None:
        """The image genimage writes: an empty, hidden firmware/ folder and no firmware.json
        (docs/linux/info-fat.md 7). No pack, logged, not warned."""
        self.pack()
        (self.w.root / "run/thimsy/info/firmware.json").unlink()
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(len(self.vfat_mounts()), 1)
        self.assertEqual(self.w.read(self.PARAM), "")
        self.assertIn("mmcblk1p5 has no firmware.json: no firmware pack", self.w.boot_log())
        self.assertNotIn("firmware.json", self.w.read("dev/kmsg"))   # a log line, not a warning


def write_device_json(w: "World", device: str) -> None:
    """A device.json shaped like the real ones: the top-level id on the second line, other
    ids later (the pad's sources)."""
    w.write("usr/share/thimsy/device.json",
            '{\n  "schema_version": 1,\n  "id": "%s",\n  "pad": {\n    "sources": [\n'
            '      {"id": "gpio-keys"}\n    ]\n  }\n}\n' % device)


def fw_json(device: str, files: Dict[str, bytes], manifest: int, packs: Optional[List[str]] = None) -> str:
    """firmware.json as the installer writes it: one line, keys sorted, no spaces
    (DEVICE-CATALOG.md 6.1, format 1)."""
    entries = ",".join('{"bytes":%d,"path":"%s","sha256":"%s","source":"linux-firmware 20260309"}'
                       % (len(b), path, hashlib.sha256(b).hexdigest()) for path, b in sorted(files.items()))
    return ('{"device":"%s","files":[%s],"format":1,"manifest_version":%d,"packs":%s,'
            '"release":"0.1.0-alpha1","written_by":"thimsy-installer test"}'
            % (device, entries, manifest, json.dumps(packs or [], separators=(",", ":"))))


@needs_sh
class TestJsonReaders(unittest.TestCase):
    """lib.sh's thimsy_json_str and thimsy_json_num take the first match of a key. firmware.json
    format 1 (DEVICE-CATALOG.md 6.1) has device, release and manifest_version only at the top
    level and packs as a list of strings, so a full manifest reads right."""

    def read(self, line: str, *keys: str) -> List[str]:
        assert SH is not None
        tmp = Path(tempfile.mkdtemp(prefix="rcs-json-"))
        try:
            # the line goes in the environment: Git for Windows' sh reworks an argument
            # that starts with "{"
            script = ('. "$1"; shift; line=$THIMSY_TEST_LINE; for k in "$@"; do '
                      'case $k in manifest_version) thimsy_json_num "$line" "$k" ;; *) thimsy_json_str "$line" "$k" ;; esac '
                      '|| JSON_OUT="<none>"; printf "%s\\n" "$JSON_OUT"; done')
            lib = LINUX / check_rcs.LIB
            r = subprocess.run(SH + ["-c", script, "sh", posix(lib)] + list(keys),
                               env=dict(os.environ, THIMSY_ROOT=posix(tmp), THIMSY_TEST_LINE=line),
                               stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, timeout=60)
            self.assertEqual(r.returncode, 0, r.stderr.decode(errors="replace"))
            return r.stdout.decode().splitlines()
        finally:
            shutil.rmtree(str(tmp), ignore_errors=True)

    def test_full_manifest_with_packs(self) -> None:
        line = fw_json("anbernic-rg-arc-d", {"release/notes.bin": b"x", "rtw88/rtw8821c_fw.bin": b"y"}, 12,
                       packs=["usb-wifi", "release"])
        self.assertIn('"packs":["usb-wifi","release"]', line)
        self.assertEqual(self.read(line, "device", "release", "manifest_version", "written_by"),
                         ["anbernic-rg-arc-d", "0.1.0-alpha1", "12", "thimsy-installer test"])

    def test_first_file_entry_is_the_first_path(self) -> None:
        line = fw_json("d", {"a/one.bin": b"1", "b/two.bin": b"2"}, 1, packs=["usb-wifi"])
        self.assertEqual(self.read(line, "path", "sha256"), ["a/one.bin", hashlib.sha256(b"1").hexdigest()])

    def test_missing_key(self) -> None:
        self.assertEqual(self.read('{"format":1}', "release", "manifest_version"), ["<none>", "<none>"])


@needs_sh
class TestDeviceId(unittest.TestCase):
    """lib.sh's thimsy_device_id takes the first "id" in device.json, which 10-erofs.sh copies into
    the root as it is. A wrong answer refuses the device's own firmware pack (S00base)."""

    def test_every_device_file_gives_its_own_id(self) -> None:
        assert SH is not None
        files = sorted(LINUX.glob("board/*/devices/*.json")) + sorted(LINUX.glob("generated/*/devices/*.json"))
        self.assertTrue(files)
        script = ('. "$1"; shift; for f in "$@"; do cat "$f" > "$R/usr/share/thimsy/device.json"; '
                  'thimsy_device_id; printf "%s\\n" "$DEVICE_ID"; done')
        tmp = Path(tempfile.mkdtemp(prefix="rcs-id-"))
        try:
            (tmp / "usr/share/thimsy").mkdir(parents=True)
            r = subprocess.run(SH + ["-c", script, "sh", posix(LINUX / check_rcs.LIB)] + [posix(f) for f in files],
                               env=dict(os.environ, THIMSY_ROOT=posix(tmp)),
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60)
            self.assertEqual(r.returncode, 0, r.stderr.decode(errors="replace"))
            self.assertEqual(r.stdout.decode().splitlines(),
                             [json.loads(f.read_text(encoding="utf-8"))["id"] for f in files])
        finally:
            shutil.rmtree(str(tmp), ignore_errors=True)


@needs_sh
class TestFindPart(unittest.TestCase):
    """lib.sh's thimsy_find_part, which picks S00base's /storage and firmware pack by GPT name."""

    def find(self, names: Dict[int, str], want: str) -> Tuple[str, str]:
        """FOUND_PART and the kernel log for a card with these entries (number: GPT name)."""
        assert SH is not None
        tmp = Path(tempfile.mkdtemp(prefix="rcs-part-"))
        try:
            for n, name in names.items():
                d = tmp / ("sys/class/block/mmcblk1/mmcblk1p%d" % n)
                d.mkdir(parents=True)
                write_lf(d / "uevent", "MAJOR=179\nMINOR=%d\nDEVNAME=mmcblk1p%d\nDEVTYPE=partition\n"
                                       "DISKSEQ=1\nPARTN=%d\n" % (16 + n, n, n)
                         + ("PARTNAME=%s\n" % name if name else ""))
            (tmp / "dev").mkdir()
            r = subprocess.run(SH + ["-c", '. "$1"; thimsy_find_part mmcblk1 "$2"; printf "%s" "$FOUND_PART"',
                                     "sh", posix(LINUX / check_rcs.LIB), want],
                               env=dict(os.environ, THIMSY_ROOT=posix(tmp)),
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60)
            self.assertEqual(r.stderr.decode(errors="replace"), "")
            kmsg = tmp / "dev/kmsg"
            return r.stdout.decode(), kmsg.read_text(encoding="utf-8") if kmsg.exists() else ""
        finally:
            shutil.rmtree(str(tmp), ignore_errors=True)

    IMAGE = {1: "uboot", 2: "boot", 3: "root", 4: "data", 5: "info", 6: "games"}

    def test_the_images_own_entry_wins_over_one_the_user_named_alike(self) -> None:
        """A partition added on a PC may have an entry's name ("parted mkpart data ext4").
        mmcblk1p10 comes before mmcblk1p4 in a glob, and S00base makes its tree, and a factory
        reset erases, in what is mounted at /storage: the lowest number is the image's own."""
        found, kmsg = self.find({**self.IMAGE, 10: "data", 12: "data"}, "data")
        self.assertEqual(found, "mmcblk1p4")
        self.assertIn("3 partitions named data on mmcblk1; using mmcblk1p4", kmsg)

    def test_one_entry_of_the_name_and_none(self) -> None:
        card = {**self.IMAGE, 7: "", 10: "database"}
        self.assertEqual(self.find(card, "data"), ("mmcblk1p4", ""))
        del card[4]
        self.assertEqual(self.find(card, "data"), ("", ""))


@needs_sh
class TestPersistReader(unittest.TestCase):
    """lib.sh's thimsy_persist, which root's deferred scripts read nano's persist.props with (review
    fix, round 2, for #58; CU-REVIEW-47): the read goes through thimsy-readfile (here its fake,
    which opens as the real one does), so a regular file of at most 1 MiB is read and a FIFO, a
    link or a bigger file under the name reads as the default; no shell test comes between a check
    and the open. thimsy_persist_rcs is the builtin reader only rcS may use (S00base, before
    nano's session can run)."""

    def read(self, make: Any, key: str = "persist.thimsy.ssh.enabled", fn: str = "thimsy_persist") -> str:
        assert SH is not None
        tmp = Path(tempfile.mkdtemp(prefix="rcs-persist-"))
        try:
            cfg = tmp / "storage/.config/thimsy"
            cfg.mkdir(parents=True)
            make(tmp, cfg / "persist.props")
            tools = tmp / "tools"
            tools.mkdir()
            write_lf(tools / "thimsy-readfile", '#!/bin/sh\nexec "%s" -I -S "%s" thimsy-readfile "$@"\n'
                     % (posix(Path(sys.executable)), posix(HERE / "rcs_fake_tool.py")))
            os.chmod(str(tools / "thimsy-readfile"), 0o755)
            lib = LINUX / check_rcs.LIB
            r = subprocess.run(SH + ["-c", '. "$1"; %s "$2" dflt; printf "%%s\\n" "$PERSIST_OUT"' % fn,
                                     "sh", posix(lib), key],
                               env=dict(os.environ, THIMSY_ROOT=posix(tmp), THIMSY_TOOLDIR=posix(tools)),
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               timeout=30)   # a blocked open would time out
            self.assertEqual(r.returncode, 0, r.stderr.decode(errors="replace"))
            return r.stdout.decode().strip()
        finally:
            shutil.rmtree(str(tmp), ignore_errors=True)

    def test_a_regular_file_is_read(self) -> None:
        for fn in ("thimsy_persist", "thimsy_persist_rcs"):
            with self.subTest(fn=fn):
                self.assertEqual(self.read(lambda tmp, p: write_lf(p, "persist.a=0\npersist.thimsy.ssh.enabled=1\n"),
                                           fn=fn), "1")
                self.assertEqual(self.read(lambda tmp, p: write_lf(p, "persist.a=0\n"), fn=fn), "dflt")
                self.assertEqual(self.read(lambda tmp, p: None, fn=fn), "dflt")          # no file
                # A later line wins.
                self.assertEqual(self.read(lambda tmp, p: write_lf(
                    p, "persist.thimsy.ssh.enabled=0\npersist.thimsy.ssh.enabled=1\n"), fn=fn), "1")

    def test_a_fifo_is_not_opened(self) -> None:
        if not hasattr(os, "mkfifo"):
            self.skipTest("no FIFOs here")
        self.assertEqual(self.read(lambda tmp, p: os.mkfifo(str(p), 0o600)), "dflt")

    @needs_links
    def test_a_link_is_not_followed(self) -> None:
        def make(tmp: Path, p: Path) -> None:
            write_lf(tmp / "elsewhere", "persist.thimsy.ssh.enabled=1\n")
            os.symlink(str(tmp / "elsewhere"), str(p))
        for fn in ("thimsy_persist", "thimsy_persist_rcs"):
            with self.subTest(fn=fn):
                self.assertEqual(self.read(make, fn=fn), "dflt")

    def test_a_file_over_its_limit_is_not_read(self) -> None:
        line = "persist.thimsy.ssh.enabled=1\n"
        pad = "persist.pad=" + "x" * 1000 + "\n"
        over = line + pad * 1100                       # over 1 MiB
        self.assertGreater(len(over), 1 << 20)
        self.assertEqual(self.read(lambda tmp, p: write_lf(p, over)), "dflt")
        self.assertEqual(self.read(lambda tmp, p: write_lf(p, line + pad * 1000)), "1")

    def test_deferred_scripts_read_through_the_tool(self) -> None:
        """No script but S00base calls the builtin reader, and lib.sh's thimsy_persist reads only
        through $READFILE (CU-REVIEW-47)."""
        lib = (LINUX / check_rcs.LIB).read_text(encoding="utf-8")
        body = lib[lib.index("thimsy_persist() {"):]
        body = body[:body.index("\n}\n")]
        self.assertIn('"$READFILE"', body)
        self.assertNotIn("[ -f", body)
        for path in sorted((LINUX / check_rcs.INITD).rglob("*")) + [
                LINUX / check_rcs.OVERLAY / "usr/share/thimsy/net" / n for n in ("wpa-action", "net.sh")]:
            if not path.is_file():
                continue
            text = path.read_text(encoding="utf-8", errors="replace")
            if path.name == "S00base":
                continue
            self.assertNotIn("thimsy_persist_rcs", text, str(path))


class TestFirmwarePackStatic(unittest.TestCase):
    def test_firmware_path_set_before_s03modules(self) -> None:
        self.assertLess(check_rcs.S_ORDER.index("S00base"), check_rcs.S_ORDER.index("S03modules"))
        self.assertLess(check_rcs.S_ORDER.index("S03modules"), check_rcs.S_ORDER.index("S04board"))
        text = (LINUX / check_rcs.INITD / "S00base").read_text(encoding="utf-8")
        start = text[text.index("start)\n"):]
        self.assertLess(start.index("mount_info"), start.index("thimsy_mark s00-done"))

    def test_no_hash_on_the_boot_path(self) -> None:
        self.assertIn("sha256sum", check_rcs.FORBIDDEN_SYNC)
        self.assertIn("SHA256SUM", check_rcs.FORBIDDEN_SYNC_VARS)
        for name in ("S00base", "S04board"):
            self.assertNotIn("SHA256SUM", (LINUX / check_rcs.INITD / name).read_text(encoding="utf-8"))
        self.assertIn('"$SHA256SUM"', (LINUX / check_rcs.INITD / "deferred/D62fwcheck").read_text(encoding="utf-8"))

    def test_s04board_reads_no_device_tree_model(self) -> None:
        text = (LINUX / check_rcs.INITD / "S04board").read_text(encoding="utf-8")
        code = "\n".join(l for l in text.splitlines() if not l.lstrip().startswith("#"))
        self.assertNotIn("device-tree", code)
        self.assertNotIn("/model", code)


# --- S04board --------------------------------------------------------------------------------

BOARD_ID = """# test
BOARD_ID_DEVICE=anbernic-rg-arc-d
BOARD_ID_MODEL=Anbernic RG ARC-D
BOARD_ID_KNOWN=1
BOARD_ID_ADC_IIO=fe720000.saradc
BOARD_ID_ADC_CHANNEL=1
BOARD_ID_ADC_VALUE=183
BOARD_ID_ADC_TOLERANCE=15
BOARD_ID_EMMC=%d
"""


@needs_sh
class TestS04Board(WorldCase):
    def setUp(self) -> None:
        super().setUp()
        self.w.standard()                       # an eMMC (mmcblk0) and two cards
        (self.w.root / "run/thimsy/log").mkdir(parents=True, exist_ok=True)
        (self.w.root / "run/thimsy/boot").mkdir(parents=True, exist_ok=True)
        self.board(emmc=1)
        self.adc("device0", "fe720000.saradc", 190)
        # The fake /proc/uptime does not move: a few looks end the eMMC wait.
        self.conf("THIMSY_EMMC_WAIT_POLLS=3")

    def conf(self, *lines: str) -> None:
        conf = self.w.read("etc/thimsy/init.conf")
        self.w.write("etc/thimsy/init.conf", conf + "".join(l + "\n" for l in lines))

    def no_emmc(self) -> None:
        """The eMMC's host has not probed yet: no mmcblk0 in /sys/class/block."""
        shutil.rmtree(str(self.w.root / "sys/class/block/mmcblk0"))

    def wait_for_log(self, text: str, proc: subprocess.Popen) -> None:
        deadline = time.monotonic() + 60
        while text not in self.w.boot_log():
            if proc.poll() is not None or time.monotonic() > deadline:
                proc.kill()
                out, err = proc.communicate()
                self.fail("no %r in the boot log\nstderr:\n%s\nboot.log:\n%s"
                          % (text, err.decode(errors="replace"), self.w.boot_log()))
            time.sleep(0.02)

    def board(self, emmc: int, text: Optional[str] = None) -> None:
        self.w.write("usr/share/thimsy/board-id", text if text is not None else BOARD_ID % emmc)

    def adc(self, node: str, name: str, raw: Optional[int]) -> None:
        # sysfs names it iio:deviceN; S04board finds it by its name file, never its number
        d = "sys/bus/iio/devices/" + node
        self.w.write(d + "/name", name + "\n")
        if raw is not None:
            self.w.write(d + "/in_voltage1_raw", "%d\n" % raw)

    def result(self) -> str:
        self.w.run(INITD + "/S04board", "start")
        return self.w.read("run/thimsy/board-check").strip()

    def wrong(self) -> Optional[str]:
        p = self.w.root / "run/thimsy/wrong-board"
        return p.read_text(encoding="utf-8").strip() if p.exists() else None

    def test_adc_in_window_boots(self) -> None:
        self.assertEqual(self.result(), "ok")
        self.assertIsNone(self.wrong())
        self.assertTrue((self.w.root / "run/thimsy/boot/s04-done").exists())
        self.assertEqual(self.w.calls(), [])           # builtins only: no program run

    def test_adc_out_of_window_writes_wrong_board(self) -> None:
        self.adc("device0", "fe720000.saradc", 400)
        self.assertTrue(self.result().startswith("wrong: the board reads 400 on ADC channel 1, not 183"))
        self.assertEqual(self.wrong(), "This card is for Anbernic RG ARC-D: the board reads 400 on ADC "
                                       "channel 1, not 183")
        self.adc("device0", "fe720000.saradc", 168)    # 183 - 15: still inside
        self.assertEqual(self.result(), "ok")
        self.assertIsNone(self.wrong())

    def test_emmc_present_on_a_no_emmc_device_is_wrong_board(self) -> None:
        self.board(emmc=0)
        self.assertEqual(self.result(), "wrong: this device has an eMMC, the card's device has none")
        self.assertIn("This card is for Anbernic RG ARC-D", self.wrong() or "")

    def test_no_emmc_on_an_emmc_device_is_wrong_board(self) -> None:
        d = self.w.disk("mmcblk0")
        d["removable_type"] = "SD"
        fake.save_disk(self.w.root, d)
        fake.sync_kernel_view(self.w.root, "mmcblk0")
        self.assertEqual(self.result(), "wrong: no eMMC found, the card's device has one")

    def test_late_emmc_is_waited_for(self) -> None:
        """The eMMC host probes asynchronously: an eMMC that appears while S04board looks
        is found, and the board is ok."""
        self.conf("THIMSY_EMMC_WAIT_CS=100000", "THIMSY_EMMC_WAIT_POLLS=100000000")
        self.no_emmc()
        proc = self.w.popen(INITD + "/S04board", "start")
        try:
            self.wait_for_log("no eMMC yet: looking again for up to 1000.00 s", proc)
            time.sleep(0.2)
            self.assertIsNone(proc.poll())                # still looking
            fake.sync_kernel_view(self.w.root, "mmcblk0")  # the host has probed
            proc.communicate(timeout=60)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.communicate()
        self.assertEqual(proc.returncode, 0)
        self.assertEqual(self.w.read("run/thimsy/board-check").strip(), "ok")
        self.assertIsNone(self.wrong())
        self.assertIn("the eMMC appeared after", self.w.boot_log())
        self.assertEqual(self.w.calls(), [])           # builtins only: no program run

    def test_emmc_wait_ends_on_the_clock(self) -> None:
        """The wait is bounded by /proc/uptime: once the clock passes the budget it stops
        and the board is wrong."""
        self.conf("THIMSY_EMMC_WAIT_CS=50", "THIMSY_EMMC_WAIT_POLLS=100000000")
        self.no_emmc()
        proc = self.w.popen(INITD + "/S04board", "start")
        try:
            self.wait_for_log("no eMMC yet: looking again for up to 0.50 s", proc)
            self.assertIsNone(proc.poll())                # the clock has not moved yet
            self.w.write("proc/uptime", "1.74 0.50\n")   # 0.49 s later: still inside
            time.sleep(0.2)
            self.assertIsNone(proc.poll())
            self.w.write("proc/uptime", "1.75 0.50\n")   # 0.50 s: the budget is spent
            proc.communicate(timeout=60)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.communicate()
        self.assertEqual(self.w.read("run/thimsy/board-check").strip(), "wrong: no eMMC found, the card's device has one")
        self.assertIn("no eMMC after 0.50 s", self.w.boot_log())

    def test_emmc_wait_is_bounded_by_looks_and_skipped_when_present(self) -> None:
        self.no_emmc()
        self.assertEqual(self.result(), "wrong: no eMMC found, the card's device has one")
        self.assertIn("no eMMC after 0.00 s (3 looks)", self.w.boot_log())
        fake.sync_kernel_view(self.w.root, "mmcblk0")
        (self.w.root / "run/thimsy/log/boot.log").unlink()
        self.assertEqual(self.result(), "ok")
        self.assertNotIn("no eMMC yet", self.w.boot_log())   # there at once: no wait
        self.board(emmc=0)
        self.no_emmc()
        self.assertEqual(self.result(), "ok")               # a device without one: no wait
        self.assertNotIn("no eMMC yet", self.w.boot_log())

    def test_iio_device_found_by_name(self) -> None:
        shutil.rmtree(str(self.w.root / "sys/bus/iio/devices"))
        self.adc("device0", "ff000000.other-adc", 999)
        self.adc("device1", "fe720000.saradc", 183)
        self.assertEqual(self.result(), "ok")
        shutil.rmtree(str(self.w.root / "sys/bus/iio/devices"))
        self.adc("device0", "ff000000.other-adc", 183)
        self.assertEqual(self.result(), "unchecked: no IIO device named fe720000.saradc")
        self.assertIsNone(self.wrong())

    def test_reads_no_device_tree_model(self) -> None:
        self.w.write("proc/device-tree/model", "Anbernic RG ARC-S\0")
        self.w.write("sys/firmware/devicetree/base/model", "Anbernic RG ARC-S\0")
        self.assertEqual(self.result(), "ok")

    def test_unknown_identity_or_no_file_is_unchecked(self) -> None:
        self.board(0, "BOARD_ID_DEVICE=x\nBOARD_ID_MODEL=X\nBOARD_ID_KNOWN=0\n")
        self.assertEqual(self.result(), "unchecked: the identity of x is not known yet")
        (self.w.root / "usr/share/thimsy/board-id").unlink()
        self.assertEqual(self.result(), "unchecked: no board identity on this card")
        self.assertIsNone(self.wrong())

    def stopped(self) -> Optional[str]:
        # In root's /run/thimsy/boot, the only place Nano takes it from (CU-REVIEW-47); never
        # in /run/thimsy, whose sticky group-writable folder lets nano move a root file in.
        self.assertFalse((self.w.root / "run/thimsy/board-stop").exists())
        p = self.w.root / "run/thimsy/boot/board-stop"
        return p.read_text(encoding="utf-8").strip() if p.exists() else None

    def enforced(self, emmc: int = 1) -> None:
        self.board(emmc, (BOARD_ID % emmc) + "BOARD_ID_ENFORCED=1\n")

    def test_not_enforced_never_stops(self) -> None:
        """W40-D16b: a family whose board check is not enforced only warns (every family today)."""
        self.adc("device0", "fe720000.saradc", 400)
        self.assertTrue(self.result().startswith("wrong: "))
        self.assertIsNotNone(self.wrong())
        self.assertIsNone(self.stopped())
        self.board(1, (BOARD_ID % 1) + "BOARD_ID_ENFORCED=0\n")
        self.assertTrue(self.result().startswith("wrong: "))
        self.assertIsNone(self.stopped())

    def test_enforced_wrong_board_stops(self) -> None:
        """W40-D16b: enforced, a mismatch writes board-stop with the card's model, which Nano
        shows before it powers off; a match writes none and removes an old one."""
        self.enforced()
        self.adc("device0", "fe720000.saradc", 400)
        self.assertTrue(self.result().startswith("wrong: the board reads 400"))
        self.assertEqual(self.stopped(), "Anbernic RG ARC-D")
        self.assertIn("board check enforced: stopping, this card is for Anbernic RG ARC-D", self.w.boot_log())
        self.adc("device0", "fe720000.saradc", 183)
        self.assertEqual(self.result(), "ok")
        self.assertIsNone(self.stopped())
        self.assertIsNone(self.wrong())

    def test_enforced_unchecked_known_identity_stops(self) -> None:
        """W40-D16b: enforced, a known identity that could not be read counts as a mismatch
        (the perfect-match rule); an identity not known yet does not."""
        self.enforced()
        shutil.rmtree(str(self.w.root / "sys/bus/iio/devices"))
        self.assertEqual(self.result(), "unchecked: no IIO device named fe720000.saradc")
        self.assertEqual(self.stopped(), "Anbernic RG ARC-D")
        self.assertIsNone(self.wrong())
        self.board(0, "BOARD_ID_DEVICE=x\nBOARD_ID_MODEL=X\nBOARD_ID_KNOWN=0\nBOARD_ID_ENFORCED=1\n")
        self.assertEqual(self.result(), "unchecked: the identity of x is not known yet")
        self.assertIsNone(self.stopped())

    def test_no_reading_is_unchecked_but_emmc_still_checked(self) -> None:
        self.adc("device0", "fe720000.saradc", None)
        os.unlink(str(self.w.root / "sys/bus/iio/devices/device0/in_voltage1_raw"))
        self.assertEqual(self.result(), "unchecked: ADC channel 1 gave no reading")
        self.board(emmc=0)
        self.assertTrue(self.result().startswith("wrong: this device has an eMMC"))


# --- D61ports: PortMaster's game (CU-PM-READY-3) ---------------------------------------------

class TestD61(WorldCase):
    D61 = INITD + "/deferred/D61ports"
    PORTS = "storage/ports"
    STAMP = "storage/.config/thimsy/root/ports-game"

    def setUp(self) -> None:
        super().setUp()
        for d in ("run/thimsy/log", "run/thimsy/boot", "run/thimsy/props", "storage/.config/thimsy/root", self.PORTS,
                  "usr/share/thimsy/portmaster/seed/ports"):
            (self.w.root / d).mkdir(parents=True, exist_ok=True)
        # In python3's place: logs its call, and does what seed.py leaves behind.
        write_lf(self.w.bin / "python3", """#!/bin/sh
echo "$*" >> "$THIMSY_ROOT/python.log"
[ -z "${THIMSY_FAKE_NO_ROOM:-}" ] || exit 3
: > "$5/.thimsy-game"
""")
        os.chmod(str(self.w.bin / "python3"), 0o755)
        # In thimsy-prop's place, and the session's: notes what is asked, does what answer/<what> says
        # (without one it answers "none") and answers.
        write_lf(self.w.bin / "thimsy-prop", """#!/bin/sh
[ "$1 $2" = "set sys.thimsy.ports.prepare" ] || exit 0
R=$THIMSY_ROOT
echo "$3" >> "$R/asked.log"
a=none
[ -f "$R/answer/$3" ] && . "$R/answer/$3"
[ -z "$a" ] || printf '%s' "$3:$a" > "$R/run/thimsy/props/sys.thimsy.ports.prepared"
""")
        os.chmod(str(self.w.bin / "thimsy-prop"), 0o755)
        self.drives("mounted")

    def session_makes(self, what: str) -> None:
        self.w.write("answer/" + what, {
            "image": "printf '/dev/loop0 /storage/ports ext4 rw 0 0\\n' >> \"$R/proc/mounts\"; a=yes\n"
                     "printf AAAA-BBBB > \"$R/run/thimsy/props/sys.thimsy.ports.image\"\n",
            "files": "mkdir -p \"$R/storage/ports/PortMaster\" \"$R/storage/ports/.home\"\n"
                     ": > \"$R/storage/ports/PortMaster/.thimsy-pin\"\n"
                     ": > \"$R/storage/ports/.home/.thimsy-copied\"; a=yes\n"}[what])

    def asked(self) -> List[str]:
        p = self.w.root / "asked.log"
        return p.read_text(encoding="utf-8").split() if p.exists() else []

    def pin(self, release: str) -> None:
        self.w.write("usr/share/thimsy/portmaster/PortMaster/.thimsy-pin", release + "\n")

    def test_all_is_ready_before_the_first_port(self) -> None:
        """CU-PM-READY-8: the image, the game in it, then the files; the next boot asks for nothing."""
        self.pin("1")
        self.session_makes("image")
        self.session_makes("files")
        self.start()
        self.assertEqual(self.asked(), ["image", "files"])
        self.assertEqual(len(self.calls()), 1)
        self.assertFalse((self.w.root / self.STAMP).exists())      # the game is in the image
        self.assertIn("PortMaster's files are ready", self.w.boot_log())
        self.start()
        self.assertEqual(self.asked(), ["image", "files"])

    DONE = "run/thimsy/boot/ports-done"
    STEPS = "run/thimsy/boot/setup.log"

    def test_the_wizard_hears_of_the_work_and_its_end(self) -> None:
        """CU-PM-READY-14: one line for the page, and the end, however it went."""
        self.pin("1")
        self.session_makes("image")
        self.session_makes("files")
        self.w.write("answer/files", self.w.read("answer/files") +
                     "[ -e \"$R/%s\" ] && echo early >> \"$R/early\"\n" % self.DONE)
        self.start()
        self.assertEqual(self.w.read(self.STEPS), "Preparing PortMaster.\n")
        self.assertTrue((self.w.root / self.DONE).is_file())
        self.assertFalse((self.w.root / "early").exists())
        # Nothing to do: no line, and the end all the same.
        for name in (self.DONE, self.STEPS):
            (self.w.root / name).unlink()
        self.start()
        self.assertTrue((self.w.root / self.DONE).is_file())
        self.assertFalse((self.w.root / self.STEPS).exists())

    def test_what_fails_does_not_hold_the_wizard(self) -> None:
        def ended(why: str) -> None:
            self.start(THIMSY_FAKE_NO_ROOM="1")
            self.assertTrue((self.w.root / self.DONE).is_file(), why)
            (self.w.root / self.DONE).unlink()

        self.pin("1")
        ended("no room")
        self.w.write("answer/image", "a=\n")
        ended("no answer")
        self.drives("checking")
        ended("the drives are not known")
        self.drives("mounted")
        self.with_list(rc=125)
        self.w.write("run/thimsy/programs.json",
                     '{"format":1,"state":"ready","drive":"","programs":{"portmaster":"missing"}}\n')
        ended("PortMaster is not on the card")
        (self.w.root / "usr/share/thimsy/programs.json").unlink()
        ended("no PortMaster in the system")

    def test_the_copy_gives_way_to_nothing_during_setup(self) -> None:
        # CU-PM-READY-15: not through thimsy-readahead, and seed.py keeps its priority too.
        write_lf(self.w.bin / "thimsy-readahead", '#!/bin/sh\necho low >> "$THIMSY_ROOT/low.log"\nshift 2\nexec "$@"\n')
        write_lf(self.w.bin / "python3", '#!/bin/sh\necho "setup=$THIMSY_PORTS_SETUP" >> "$THIMSY_ROOT/python.log"\n')
        for name in ("thimsy-readahead", "python3"):
            os.chmod(str(self.w.bin / name), 0o755)
        self.w.write("run/thimsy/props/sys.gammaos.nano.setup_active", "1")
        self.start()
        self.assertEqual(self.calls(), ["setup=1"])
        self.assertFalse((self.w.root / "low.log").exists())
        (self.w.root / self.STAMP).unlink()
        self.w.write("run/thimsy/props/sys.gammaos.nano.setup_active", "0")
        self.start()
        self.assertEqual(self.calls(), ["setup=1", "setup="])
        self.assertTrue((self.w.root / "low.log").exists())

    def test_another_release_is_prepared_again(self) -> None:
        self.pin("1")
        self.mounted()
        self.session_makes("files")
        self.start()
        self.pin("2")
        self.start()
        self.assertEqual(self.asked(), ["files", "files"])
        self.start()
        self.assertEqual(len(self.asked()), 2)
        # Cut in the middle, or another card's image: not ready, whatever root's mark says.
        copying = self.w.root / self.PORTS / "PortMaster/.thimsy-copying"
        self.w.write(self.PORTS + "/PortMaster/.thimsy-copying", "")
        self.start()
        self.assertEqual(len(self.asked()), 3)
        copying.unlink()
        (self.w.root / self.PORTS / ".home/.thimsy-copied").unlink()
        self.start()
        self.assertEqual(len(self.asked()), 4)

    def test_a_new_list_of_programs_is_a_new_release(self) -> None:
        self.with_list()
        self.mounted()
        self.session_makes("files")
        self.start()
        self.start()
        self.assertEqual(self.asked(), ["files"])
        self.w.write("usr/share/thimsy/programs.json", '{"other":1}\n')
        self.start()
        self.assertEqual(self.asked(), ["files", "files"])

    def test_no_image_leaves_all_as_it_was(self) -> None:
        # FAT, little room, no drive: the game goes in the plain folder, where nothing else is prepared.
        self.pin("1")
        self.start()
        self.assertEqual(self.asked(), ["image"])
        self.assertEqual(len(self.calls()), 1)
        self.assertTrue((self.w.root / self.STAMP).is_file())
        self.start()
        self.assertEqual(self.asked(), ["image", "image"])         # there may be room now
        self.assertEqual(len(self.calls()), 1)

    def test_an_image_the_user_deleted_is_not_made_ahead_again(self) -> None:
        self.session_makes("image")
        self.start()
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n")
        self.start()
        self.assertEqual(self.asked(), ["image"])
        # Nor one that was there before this was ever asked.
        (self.w.root / "storage/.config/thimsy/root/ports-image").unlink()
        self.mounted()
        self.start()
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n")
        self.start()
        self.assertEqual(self.asked(), ["image"])

    def test_each_card_gets_its_image_ahead_once(self) -> None:
        def out() -> None:
            self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n")
            self.w.write("run/thimsy/props/sys.thimsy.ports.image", "")

        mark = self.w.root / "storage/.config/thimsy/root/ports-image"
        self.session_makes("image")
        self.start()
        self.assertEqual(mark.read_text(encoding="utf-8"), "AAAA-BBBB\n")
        out()
        self.drives("mounted", card="CCCC-DDDD")            # another games card
        self.w.write("answer/image", "a=none\n")            # no room on it: asked again at the next boot
        self.start()
        self.assertEqual(self.asked(), ["image", "image"])
        self.assertEqual(mark.read_text(encoding="utf-8"), "AAAA-BBBB\n")
        self.w.write("answer/image", "printf '/dev/loop0 /storage/ports ext4 rw 0 0\\n' >> \"$R/proc/mounts\"; a=yes\n"
                                     "printf CCCC-DDDD > \"$R/run/thimsy/props/sys.thimsy.ports.image\"\n")
        self.start()
        self.assertEqual(mark.read_text(encoding="utf-8"), "AAAA-BBBB\nCCCC-DDDD\n")
        for card in ("CCCC-DDDD", "AAAA-BBBB"):             # both had theirs
            out()
            self.drives("mounted", card=card)
            self.start()
        self.assertEqual(len(self.asked()), 3)
        # The emulator files' card, with its serial, goes before the boot card.
        self.w.write("storage/.config/thimsy/persist.props", "persist.gammaos.nano.emu_sd_card=EEEE-FFFF#0x12\n")
        self.w.write("answer/image", "a=none\n")
        self.start()
        self.assertEqual(len(self.asked()), 4)
        self.w.write("storage/.config/thimsy/persist.props", "persist.gammaos.nano.emu_sd_card=CCCC-DDDD#0x12\n")
        self.start()
        self.assertEqual(len(self.asked()), 4)

    def test_no_answer_leaves_all_for_the_next_boot(self) -> None:
        self.w.write("answer/image", "a=\n")
        self.start()
        self.assertEqual(self.calls(), [])
        self.assertFalse((self.w.root / self.STAMP).exists())
        self.assertIn("next boot", self.w.boot_log())
        # An answer to another question is none.
        self.pin("1")
        self.mounted()
        self.w.write("answer/files", "a=\n")
        self.w.write("run/thimsy/props/sys.thimsy.ports.prepared", "image:yes")
        self.start()
        self.assertFalse((self.w.root / "storage/.config/thimsy/root/ports-files").exists())

    def test_without_portmaster_on_the_card_no_image_is_made(self) -> None:
        self.with_list(rc=125)
        self.w.write("run/thimsy/programs.json",
                     '{"format":1,"state":"ready","drive":"","programs":{"portmaster":"missing"}}\n')
        self.start()
        self.assertEqual(self.asked(), [])

    def drives(self, state: str, done: str = "1", card: str = "AAAA-BBBB") -> None:
        self.w.write("run/thimsy/props/sys.thimsy.boot.deferred_done", done)
        self.w.write("run/thimsy/volumes.json",
                     '{"version":1,"volumes":[{"id":"","state":"no_id","label":"\\"id\\"","boot_disk":true},'
                     '{"id":"9999-0000","state":"mounted","boot_disk":false},'
                     '{"id":"%s","state":"%s","boot_disk":true}]}\n' % (card, state))

    def image(self) -> None:
        self.w.write("storage/AAAA-BBBB/Thimsy/PortMaster.img", "x")

    def mounted(self) -> None:
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n/dev/loop0 /storage/ports ext4 rw 0 0\n")
        self.w.write("run/thimsy/props/sys.thimsy.ports.image", "AAAA-BBBB")

    def start(self, wait: str = "0", before: str = "", **env: str) -> None:
        """start, and its work in the background to the end (it keeps no pipe of start's)."""
        text = before + '. "$1" start; wait'
        assert SH is not None
        subprocess.run(SH + ["-c", text, "sh", posix(self.w.root / self.D61)],
                       env=self.w._env(dict({"THIMSY_PORTS_WAIT_S": wait, "THIMSY_PORTS_ASK_S": "0"}, **env)), check=True, timeout=60)

    def with_list(self, rc: int = 0) -> None:
        """A system whose PortMaster is a file on the games drive: nothing of it is in the root, and the
        tool runs the command with it in place (or says 125)."""
        shutil.rmtree(str(self.w.root / "usr/share/thimsy/portmaster"))
        self.w.write("usr/share/thimsy/programs.json", "{}\n")
        self.w.write("usr/libexec/thimsy/program", """#!/bin/sh
echo "$1 $2 $3" >> "$THIMSY_ROOT/program.log"
[ %d = 0 ] || exit %d
shift 3
exec "$@"
""" % (rc, rc))
        os.chmod(str(self.w.root / "usr/libexec/thimsy/program"), 0o755)
        self.look("ready")

    def look(self, state: str) -> None:
        self.w.write("run/thimsy/programs.json", '{"format":1,"state":"%s","drive":"","programs":{"portmaster":"ok"}}\n' % state)

    def test_the_first_look_at_the_programs_is_waited_for(self) -> None:
        self.with_list()
        for state in ("preparing", "nodrive"):
            self.look(state)
            self.start()
            self.assertEqual(self.calls(), [], state)
            self.assertFalse((self.w.root / self.STAMP).exists(), state)
        (self.w.root / "run/thimsy/programs.json").unlink()   # the menu has not shown yet
        self.start()
        self.assertEqual(self.calls(), [])
        self.look("ready")
        self.start()
        self.assertEqual(len(self.calls()), 1)

    def test_no_games_drive_does_not_hold_the_wizard(self) -> None:
        """CU-PM-READY-14: "nodrive" is waited for a few seconds in setup, the whole time without the wizard
        or while a card is checked (it may be the games drive, or have the ports' image)."""
        self.with_list()
        self.look("nodrive")
        # In sleep's place: counts, and does what sleep.sh says.
        sleep = 'sleep() { echo >> "$R/slept"; [ ! -f "$R/sleep.sh" ] || . "$R/sleep.sh"; }\n'
        slept = self.w.root / "slept"

        def waited(setup: str) -> int:
            self.w.write("run/thimsy/props/sys.gammaos.nano.setup_active", setup)
            self.start(wait="12", before=sleep)
            self.assertTrue((self.w.root / self.DONE).is_file())
            n = len(slept.read_text(encoding="utf-8").splitlines())
            for p in (slept, self.w.root / self.DONE):
                p.unlink()
            return n

        self.assertEqual(waited("1"), 5)
        self.assertEqual(waited("0"), 12)
        self.drives("checking")
        self.assertEqual(waited("1"), 12)
        self.drives("mounted")
        self.assertEqual(self.calls(), [])
        self.assertFalse((self.w.root / self.STEPS).exists())
        # A drive that comes within them is used.
        self.w.write("sleep.sh", 'printf \'{"state":"ready","programs":{"portmaster":"ok"}}\' > "$R/run/thimsy/programs.json"\n')
        self.assertEqual(waited("1"), 1)
        self.assertEqual(len(self.calls()), 1)

    def test_from_a_program_on_the_games_drive(self) -> None:
        self.with_list()
        self.start()
        self.assertEqual(self.w.read("program.log"), "run portmaster --\n")
        self.assertEqual(len(self.calls()), 1)
        self.assertIn("/usr/share/thimsy/portmaster/seed.py game", self.calls()[0])
        self.assertTrue((self.w.root / self.STAMP).exists())
        self.start()   # once
        self.assertEqual(len(self.calls()), 1)

    def test_a_program_that_is_not_there(self) -> None:
        self.with_list(rc=125)
        self.start()
        self.assertEqual(self.calls(), [])
        self.assertFalse((self.w.root / self.STAMP).exists())   # it may come: asked again
        self.assertIn("PortMaster is not on this card", self.w.boot_log())

    def calls(self) -> List[str]:
        p = self.w.root / "python.log"
        return p.read_text(encoding="utf-8").splitlines() if p.exists() else []

    def test_installed_once_in_the_plain_folder(self) -> None:
        self.w.write("storage/.config/thimsy/persist.props", "persist.gammaos.nano.esde.dir=/storage/AAAA-BBBB/ES-DE\n")
        self.start()
        self.assertEqual(len(self.calls()), 1)
        call = self.calls()[0].replace(posix(self.w.root), "")
        self.assertEqual(call, "-I /usr/share/thimsy/portmaster/seed.py game /usr/share/thimsy/portmaster/seed/ports "
                               "/storage/ports /storage/AAAA-BBBB/ES-DE")
        self.assertTrue((self.w.root / self.STAMP).is_file())
        self.start()
        self.assertEqual(len(self.calls()), 1)

    def test_the_copy_gives_way_to_a_game(self) -> None:
        # CU-KERNEL-CLEAN-3: through thimsy-readahead, which gives it a session of its own; the tests
        # around this one have no such program.
        write_lf(self.w.bin / "thimsy-readahead", '#!/bin/sh\necho "$1 $2 ${3##*/}" >> "$THIMSY_ROOT/low.log"\n'
                                                  'shift 2\nexec "$@"\n')
        os.chmod(str(self.w.bin / "thimsy-readahead"), 0o755)
        self.start(THIMSY_FAKE_NO_ROOM="1")
        self.assertEqual(self.w.read("low.log"), "--run - python3\n")
        self.assertIn("not installed", self.w.boot_log())       # its exit status comes through
        self.start()
        self.assertEqual(len(self.calls()), 2)
        self.assertTrue((self.w.root / self.STAMP).is_file())

    def test_not_again_when_the_folder_moved_into_an_image_that_is_out(self) -> None:
        self.start()
        shutil.rmtree(self.w.root / self.PORTS)
        (self.w.root / self.PORTS).mkdir()
        self.start()
        self.assertEqual(len(self.calls()), 1)

    def test_a_power_cut_between_the_two_marks_is_made_good(self) -> None:
        self.w.write(self.PORTS + "/.thimsy-game", "")
        self.start()
        self.assertEqual(self.calls(), [])
        self.assertTrue((self.w.root / self.STAMP).is_file())

    def test_a_mounted_image_gets_it_and_the_plain_folder_stays_unmarked(self) -> None:
        self.image()
        self.mounted()
        self.start()
        self.assertEqual(len(self.calls()), 1)
        self.assertFalse((self.w.root / self.STAMP).exists())

    def test_an_image_from_another_device_gets_it_too(self) -> None:
        self.w.write(self.STAMP, "")
        self.image()
        self.mounted()
        self.start()
        self.assertEqual(len(self.calls()), 1)

    def test_an_image_that_does_not_mount_leaves_it_for_the_next_boot(self) -> None:
        self.image()
        self.start()
        self.assertEqual(self.calls(), [])
        self.assertIn("next boot", self.w.boot_log())

    def test_drives_not_known_yet_leave_it_for_the_next_boot(self) -> None:
        for state, done in (("mounted", "0"), ("checking", "1")):
            with self.subTest(state=state, done=done):
                self.drives(state, done)
                self.start()
                self.assertEqual(self.calls(), [])

    def test_no_room_is_tried_again(self) -> None:
        self.start(THIMSY_FAKE_NO_ROOM="1")
        self.assertFalse((self.w.root / self.STAMP).exists())
        self.start()
        self.assertTrue((self.w.root / self.STAMP).is_file())

    def test_an_image_without_portmaster_does_nothing(self) -> None:
        shutil.rmtree(self.w.root / "usr/share/thimsy/portmaster")
        self.w.run(self.D61, "start")
        self.w.run(self.D61, "stop")
        self.assertEqual(self.calls(), [])

    def test_start_does_not_wait_for_the_copy(self) -> None:
        # rcD, and with it the session's boot, goes on while the drives are awaited.
        self.drives("checking")
        t = time.monotonic()
        self.w.run(self.D61, "start", env={"THIMSY_PORTS_WAIT_S": "8"})
        self.assertLess(time.monotonic() - t, 6)
        self.drives("mounted")      # let it end before the folder goes
        for _ in range(100):
            if self.calls():
                break
            time.sleep(0.1)
        self.assertEqual(len(self.calls()), 1)
        time.sleep(1)


# --- D62fwcheck -------------------------------------------------------------------------------

@needs_sh
class TestD62(WorldCase):
    D62 = INITD + "/deferred/D62fwcheck"
    FILES = {"rtw88/rtw8821c_fw.bin": b"rtw firmware\n", "rtl_bt/rtl8821cs_fw.bin": b"bt firmware\n",
             "LICENCES/LICENCE.rtlwifi_firmware.txt": b"licence\n"}

    def setUp(self) -> None:
        super().setUp()
        if shutil.which("sha256sum") is None:
            self.skipTest("no sha256sum here")
        (self.w.root / "run/thimsy/log").mkdir(parents=True, exist_ok=True)
        (self.w.root / "storage/.config/thimsy").mkdir(parents=True, exist_ok=True)
        for path, data in self.FILES.items():
            f = self.w.root / "run/thimsy/info/firmware" / path
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_bytes(data)
        self.manifest(3)

    def manifest(self, n: int, files: Optional[Dict[str, bytes]] = None) -> None:
        self.w.write("run/thimsy/info/firmware.json", fw_json("anbernic-rg-arc-d", files or self.FILES, n))

    def start(self) -> None:
        """start, and its work in the background to the end (it keeps no pipe of start's)."""
        assert SH is not None
        subprocess.run(SH + ["-c", '. "$1" start; wait', "sh", posix(self.w.root / self.D62)],
                       env=self.w._env(None), check=True, timeout=60)

    def hashes(self) -> int:
        return sum(1 for c in self.w.calls() if c["tool"] == "sha256sum")

    def test_check_once_per_pack(self) -> None:
        self.start()
        cfg = self.w.root / "storage/.config/thimsy"
        self.assertEqual((cfg / "firmware-check").read_text(encoding="utf-8"), "ok\n")
        self.assertEqual((cfg / "root/firmware-check.key").read_text(encoding="utf-8"), "0.1.0-alpha1 3\n")
        self.assertEqual(self.hashes(), 3)
        self.assertIn("firmware pack 0.1.0-alpha1 3: 3 files, all match", self.w.boot_log())
        self.start()
        self.assertEqual(self.hashes(), 3)            # the same pack: not checked again
        self.manifest(4)
        self.start()
        self.assertEqual(self.hashes(), 6)
        self.assertEqual((cfg / "root/firmware-check.key").read_text(encoding="utf-8"), "0.1.0-alpha1 4\n")

    def test_mismatch_listed(self) -> None:
        files = dict(self.FILES)
        files["brcm/missing.bin"] = b"never written\n"
        files["rtl_bt/rtl8821cs_fw.bin"] = b"what the installer meant\n"
        self.manifest(5, files)
        self.start()
        got = (self.w.root / "storage/.config/thimsy/firmware-check").read_text(encoding="utf-8")
        self.assertEqual(sorted(got.splitlines()), ["differs rtl_bt/rtl8821cs_fw.bin", "missing brcm/missing.bin"])
        self.assertIn("2 of 4 files missing or changed", self.w.boot_log())

    def test_a_manifest_that_checks_nothing_is_not_ok(self) -> None:
        """A firmware.json cut short, or with no file list, read as "ok" with 0 files checked. A
        pack that says it has no files is one."""
        whole = fw_json("anbernic-rg-arc-d", self.FILES, 6)
        out = self.w.root / "storage/.config/thimsy/firmware-check"
        first = whole.index('"sha256"')
        for text, last in (("", "differs firmware.json"), ("{}", "differs firmware.json"),
                           (whole[:first], "differs firmware.json"),
                           (whole[:whole.index('"format"')], "differs firmware.json"),
                           (fw_json("anbernic-rg-arc-d", {}, 6), "ok")):
            with self.subTest(text=text[:60]):
                (self.w.root / "storage/.config/thimsy/root/firmware-check.key").unlink(missing_ok=True)
                self.w.write("run/thimsy/info/firmware.json", text)
                self.start()
                self.assertEqual(out.read_text(encoding="utf-8").splitlines(), [last])

    def test_manifest_with_packs_is_keyed_and_checked(self) -> None:
        """A non-empty packs list (pack ids, strings) between files and release: the key is still
        the top-level release and manifest_version, and every file is still checked."""
        self.w.write("run/thimsy/info/firmware.json",
                     fw_json("anbernic-rg-arc-d", self.FILES, 7, packs=["usb-wifi"]))
        self.start()
        cfg = self.w.root / "storage/.config/thimsy"
        self.assertEqual((cfg / "firmware-check").read_text(encoding="utf-8"), "ok\n")
        self.assertEqual((cfg / "root/firmware-check.key").read_text(encoding="utf-8"), "0.1.0-alpha1 7\n")
        self.assertEqual(self.hashes(), 3)
        self.assertIn("firmware pack 0.1.0-alpha1 7: 3 files, all match", self.w.boot_log())

    # CU-REVIEW-48: the result is in the config folder, which nano may write, where Nano reads
    # it; its temporary file and key are in root/ there, where nano can make no name. Planted
    # links at the old config-folder places (the key naming this pack) and in root/ do not skip
    # or take the check. A folder with a file in it under the result's name is not removed
    # recursively (Nano is up; a component swapped for a link could walk root's rm out of the
    # config folder): it is left with a warning, no result is published and no key written, so
    # the next boot checks again after S00base has removed it before Nano. A link to a folder
    # there is unlinked and leaves nothing inside that folder (ln -n).
    @needs_links
    def test_planted_names_are_not_followed(self) -> None:
        cfg = self.w.root / "storage/.config/thimsy"
        victim = self.w.root / "victim"
        write_lf(victim, "keep\n")
        key_victim = self.w.root / "key-victim"
        write_lf(key_victim, "0.1.0-alpha1 3\n")      # this pack's key, through a link
        (cfg / "root").mkdir()
        os.symlink(str(victim), str(cfg / "firmware-check.tmp"))
        os.symlink(str(key_victim), str(cfg / "firmware-check.key"))
        os.symlink(str(victim), str(cfg / "root/firmware-check.tmp"))
        os.symlink(str(key_victim), str(cfg / "root/firmware-check.key"))
        (cfg / "firmware-check" / "inside").mkdir(parents=True)
        self.start()
        self.assertEqual(self.hashes(), 3)            # the linked key did not skip the check
        self.assertEqual(victim.read_text(encoding="utf-8"), "keep\n")
        self.assertEqual(key_victim.read_text(encoding="utf-8"), "0.1.0-alpha1 3\n")
        # The planted folder is left, nothing is linked into it, and no key
        # is written, so the pack is checked again at the next boot.
        self.assertTrue((cfg / "firmware-check" / "inside").is_dir())
        self.assertEqual(list((cfg / "firmware-check").iterdir()),
                         [cfg / "firmware-check" / "inside"])
        self.assertTrue((cfg / "root/firmware-check.key").is_symlink())   # not written
        self.assertIn("firmware-check could not be taken: the result is not published",
                      self.w.boot_log())
        # S00base removes the planted folder before Nano at the next boot;
        # the check then publishes and writes its key.
        shutil.rmtree(str(cfg / "firmware-check"))
        self.start()
        self.assertEqual(self.hashes(), 6)            # checked again: no key was written
        self.assertTrue((cfg / "firmware-check").is_file()
                        and not (cfg / "firmware-check").is_symlink())
        self.assertEqual((cfg / "firmware-check").read_text(encoding="utf-8"), "ok\n")
        self.assertEqual((cfg / "firmware-check").stat().st_mode & 0o777, 0o644)
        self.assertTrue((cfg / "root/firmware-check.key").is_file()
                        and not (cfg / "root/firmware-check.key").is_symlink())
        self.assertEqual((cfg / "root/firmware-check.key").read_text(encoding="utf-8"),
                         "0.1.0-alpha1 3\n")
        self.assertFalse((cfg / "root/firmware-check.tmp").exists())
        # A link to a folder under the result's name is replaced at the next pack, and nothing
        # is created inside that folder.
        elsewhere = self.w.root / "elsewhere"
        elsewhere.mkdir()
        (cfg / "firmware-check").unlink()
        os.symlink(str(elsewhere), str(cfg / "firmware-check"))
        self.manifest(4)
        self.start()
        self.assertEqual(list(elsewhere.iterdir()), [])
        self.assertFalse((cfg / "firmware-check").is_symlink())
        self.assertEqual((cfg / "firmware-check").read_text(encoding="utf-8"), "ok\n")
        self.assertEqual((cfg / "root/firmware-check.key").read_text(encoding="utf-8"),
                         "0.1.0-alpha1 4\n")
        # A key in the config folder itself is not adopted, however root's
        # it looks: a hard link nano planted to a root:nano file there
        # (persist.lock) passes thimsy_own_file, and a key naming this pack
        # would skip the check. The pack is checked again and the old name
        # is left where it is.
        (cfg / "firmware-check.key").unlink()
        write_lf(cfg / "persist.lock", "0.1.0-alpha1 5\n")
        os.link(str(cfg / "persist.lock"), str(cfg / "firmware-check.key"))
        (cfg / "root/firmware-check.key").unlink()
        self.manifest(5)
        self.start()
        self.assertEqual(self.hashes(), 12)           # pack 5 was checked again
        self.assertEqual((cfg / "firmware-check.key").read_text(encoding="utf-8"),
                         "0.1.0-alpha1 5\n")
        self.assertEqual((cfg / "persist.lock").stat().st_nlink, 2)
        self.assertEqual((cfg / "root/firmware-check.key").read_text(encoding="utf-8"),
                         "0.1.0-alpha1 5\n")

    def test_no_pack_is_quiet(self) -> None:
        (self.w.root / "run/thimsy/info/firmware.json").unlink()
        self.start()
        self.assertFalse((self.w.root / "storage/.config/thimsy/firmware-check").exists())
        self.assertIn("no firmware pack to check", self.w.boot_log())

    def test_start_does_not_wait_for_the_sums(self) -> None:
        """CU-SETUP-WORK-3: rcD, and with it the wizard's page and D61ports, goes on meanwhile."""
        os.rename(str(self.w.bin / "sha256sum"), str(self.w.bin / "sha256sum.was"))
        write_lf(self.w.bin / "sha256sum", '#!/bin/sh\nwhile [ ! -e "$THIMSY_ROOT/go" ]; do sleep 0.05; done\nexec sha256sum "$@"\n')
        os.chmod(str(self.w.bin / "sha256sum"), 0o755)
        key = self.w.root / "storage/.config/thimsy/root/firmware-check.key"
        self.w.run(self.D62, "start")
        self.assertFalse(key.exists())
        self.w.write("go", "")
        until = time.monotonic() + 30
        while "3 files, all match" not in self.w.boot_log() and time.monotonic() < until:
            time.sleep(0.05)
        self.assertEqual(key.read_text(encoding="utf-8"), "0.1.0-alpha1 3\n")

    def test_the_sums_give_way_to_everything(self) -> None:
        write_lf(self.w.bin / "thimsy-readahead", '#!/bin/sh\necho "$1 $2 ${3##*/}" >> "$THIMSY_ROOT/low.log"\n'
                                                  'shift 2\nexec "$@"\n')
        os.chmod(str(self.w.bin / "thimsy-readahead"), 0o755)
        self.start()
        self.assertEqual(self.w.read("low.log"), "--run - sha256sum\n" * 3)
        self.assertEqual(self.w.read("storage/.config/thimsy/firmware-check"), "ok\n")


# --- S02props, S03modules, D05family, D10cards, rcS ------------------------------

@needs_sh
class TestPropsAndFamily(WorldCase):
    def setUp(self) -> None:
        super().setUp()
        for d in ("run/thimsy/props/ro", "run/thimsy/log", "run/thimsy/boot"):
            (self.w.root / d).mkdir(parents=True, exist_ok=True)
        cpu = "sys/devices/system/cpu/cpufreq"
        self.w.write(cpu + "/policy0/scaling_governor", "schedutil\n")
        self.w.write("sys/class/devfreq/fde60000.gpu/governor", "simple_ondemand\n")

    def test_family_from_prop(self) -> None:
        self.w.run(INITD + "/S02props", "start", env={"THIMSY_FAKE_FAMILY": "rk3566"})
        self.assertEqual(self.w.read("run/thimsy/family"), "rk3566\n")
        calls = [c["args"] for c in self.w.calls() if c["tool"] == "thimsy-prop"]
        self.assertEqual(len(calls), 1)
        args = calls[0]
        self.assertEqual(args[0], "boot")
        self.assertEqual(len(args), 9)
        opts = dict(zip(args[1::2], args[2::2]))
        self.assertEqual(sorted(opts), ["--build", "--defaults", "--device", "--install"])
        self.assertTrue(opts["--device"].endswith("/usr/share/thimsy/device.json"))
        self.assertTrue(opts["--build"].endswith("/usr/share/thimsy/build.props"))
        # G2e-14: the card's thimsy/ folder on the data partition, not /boot.
        self.assertTrue(opts["--install"].endswith("/storage/thimsy/install.json"))
        # OA-35: thimsy-data's copy of mods/nano-theme.props (thimsy-data.mk installs it there).
        self.assertTrue(opts["--defaults"].endswith("/usr/share/thimsy/persist-defaults.props"))

    def test_install_json_path_matches_thimsy_prop(self) -> None:
        # thimsy-prop's own default (for a shell user) is the path S02props passes.
        path = LINUX.parent / "libthimsy" / "tools" / "thimsy-prop.cpp"
        if not path.is_file():
            self.skipTest("no libthimsy/ beside linux/")
        src = path.read_text(encoding="utf-8")
        self.assertIn('envOr("THIMSY_INSTALL_JSON", "/storage/thimsy/install.json")', src)
        self.assertIn('envOr("THIMSY_DEVICE_JSON", "/usr/share/thimsy/device.json")', src)
        self.assertIn('envOr("THIMSY_BUILD_PROPS", "/usr/share/thimsy/build.props")', src)

    def test_defaults_are_seeded_by_thimsy_prop(self) -> None:
        """OA-35, OA-36: Android's theme settings (persist-defaults.props, from mods/nano-theme.props)
        are stored by thimsy-prop boot --defaults (libthimsy's C++, tested in thimsy_prop_test.cpp),
        not by a loop in the script: with a defaults file and a persist.props that lacks its keys,
        S02props makes one call, boot, and writes no setting itself."""
        self.w.write("usr/share/thimsy/persist-defaults.props",
                     "persist.gammaos.nano.ndstheme=3\npersist.gammaos.nano.nav_sounds=0\n")
        self.w.write("storage/.config/thimsy/persist.props", "persist.thimsy.wifi.enabled=1\n")
        self.w.run(INITD + "/S02props", "start")
        calls = [c["args"] for c in self.w.calls() if c["tool"] == "thimsy-prop"]
        self.assertEqual([a[0] for a in calls], ["boot"])
        self.assertIn("--defaults", calls[0])
        self.assertEqual(self.w.read("storage/.config/thimsy/persist.props"), "persist.thimsy.wifi.enabled=1\n")
        src = (OVERLAYS[0] / INITD / "S02props").read_text(encoding="utf-8")
        for gone in ("persist_defaults", "thimsy_persist", '"$PROP" set', "prefs: keys from"):
            self.assertNotIn(gone, src)

    def test_thimsy_prop_boot_warnings(self) -> None:
        # W8-DEFAULTS-11: a defaults line thimsy-prop refuses makes it exit 2 (sealed, with
        # warnings): S02props says so, not "failed", and goes on to the family.
        self.w.run(INITD + "/S02props", "start", env={"THIMSY_FAKE_FAIL": "thimsy-prop"})
        log = self.w.boot_log()
        self.assertIn("thimsy-prop boot: sealed with warnings", log)
        self.assertNotIn("boot failed", log)
        self.assertEqual(self.w.read("run/thimsy/family"), "rk3566\n")

    def test_thimsy_prop_boot_failure_is_a_warning(self) -> None:
        # Any other non-zero exit (here 1) is a failure: S02props warns with the code and goes on
        # to the family.
        self.w.run(INITD + "/S02props", "start", env={"THIMSY_FAKE_FAIL": "thimsy-prop-io"})
        log = self.w.boot_log()
        self.assertIn("thimsy-prop boot failed (1)", log)
        self.assertNotIn("sealed with warnings", log)
        self.assertEqual(self.w.read("run/thimsy/family"), "rk3566\n")

    def test_no_warning_when_thimsy_prop_boot_succeeds(self) -> None:
        self.w.run(INITD + "/S02props", "start")
        self.assertNotIn("thimsy-prop boot", self.w.boot_log())

    def test_family_from_the_only_family_dir(self) -> None:
        self.w.run(INITD + "/S02props", "start")
        self.assertEqual(self.w.read("run/thimsy/family"), "rk3566\n")

    def test_unknown_family_with_two_dirs(self) -> None:
        (self.w.root / "usr/share/thimsy/family/h700").mkdir(parents=True)
        self.w.run(INITD + "/S02props", "start")
        self.assertEqual(self.w.read("run/thimsy/family"), "")
        self.assertIn("family unknown", self.w.boot_log())

    def test_modules_and_governors(self) -> None:
        self.w.run(INITD + "/S02props", "start",
                   env={"THIMSY_FAKE_FAMILY": "rk3566", "THIMSY_FAKE_MODULES": "joypad rumble"})
        self.w.run(INITD + "/S03modules", "start")
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "modprobe"],
                         [["joypad"], ["rumble"]])
        cpu = "sys/devices/system/cpu/cpufreq/policy0/scaling_governor"
        self.assertEqual(self.w.read(cpu).strip(), "performance")
        self.assertEqual(self.w.read("sys/class/devfreq/fde60000.gpu/governor").strip(),
                         "performance")
        # The full clock outlasts Nano's splash, which starts the deferred scripts: the session's
        # Perf module ends it once the menu shows.
        self.w.run(INITD + "/deferred/D05family", "start")
        self.assertEqual(self.w.read(cpu).strip(), "performance")
        self.assertEqual(self.w.read("sys/class/devfreq/fde60000.gpu/governor").strip(),
                         "performance")

    BOOT = "run/thimsy/boot/"

    def modprobes(self) -> List[str]:
        return [c["args"][0] for c in self.w.calls() if c["tool"] == "modprobe"]

    def wait_for(self, rel: str) -> None:
        end = time.monotonic() + 20
        while not (self.w.root / rel).exists():
            self.assertLess(time.monotonic(), end, "%s did not appear" % rel)
            time.sleep(0.02)

    ARC_D = "panfrost goodix_ts pwrseq_simple rtw88_8821cs hci_uart"
    CHIP = "sys/bus/sdio/devices/mmc3_0001_1/class"   # colons on the device; Windows takes none in a name
    D12 = INITD + "/deferred/D12drivers"

    def with_modules(self, names: str) -> None:
        self.w.run(INITD + "/S02props", "start", env={"THIMSY_FAKE_MODULES": names})

    def test_late_drivers_are_left_for_after_the_menu(self) -> None:
        # BOOT-1S 1.3: S03modules loads the GPU's and says that the others come.
        self.with_modules(self.ARC_D)
        self.w.run(INITD + "/S03modules", "start")
        self.wait_for(self.BOOT + "gpudriver-done")
        self.assertEqual(self.modprobes(), ["panfrost"])
        self.assertTrue((self.w.root / self.BOOT / "s03-done").exists())
        self.assertTrue((self.w.root / self.BOOT / "late-modules").exists())
        self.assertFalse((self.w.root / self.BOOT / "late-modules-done").exists())

    def test_the_gpus_driver_loads_beside_the_scripts(self) -> None:
        # BOOT-1S 1.5: S03modules is done while it loads; the session waits for the mark. The family's hook runs
        # at once for the CPU, and again when the GPU has a clock to set.
        gov = "sys/class/devfreq/fde60000.gpu/governor"
        cpu = "sys/devices/system/cpu/cpufreq/policy0/scaling_governor"
        self.w.write(cpu, "schedutil\n")
        self.w.write(".hold-panfrost", "")
        self.with_modules("panfrost joydev")
        self.w.write("run/thimsy/family", "rk3566\n")
        hook = LINUX / "board/rk3566/common/rootfs-overlay/usr/share/thimsy/family/rk3566/hook"
        self.w.write("usr/share/thimsy/family/rk3566/hook", hook.read_text(encoding="utf-8"))
        self.w.run(INITD + "/S03modules", "start")
        self.assertTrue((self.w.root / self.BOOT / "s03-done").exists())
        self.assertTrue((self.w.root / self.BOOT / "gpudriver").exists())
        self.assertFalse((self.w.root / self.BOOT / "gpudriver-done").exists())
        self.assertIn("joydev", self.modprobes())   # one that is not known is waited for
        self.assertEqual(self.w.read(cpu), "performance\n")
        self.w.write(gov, "simple_ondemand\n")
        (self.w.root / ".hold-panfrost").unlink()
        self.wait_for(self.BOOT + "gpudriver-done")
        self.assertEqual(self.w.read(gov), "performance\n")

    def test_a_gpu_driver_that_does_not_load_is_said_and_marked(self) -> None:
        self.with_modules("panfrost")
        self.w.run(INITD + "/S03modules", "start", env={"THIMSY_FAKE_FAIL": "panfrost"})
        self.wait_for(self.BOOT + "gpudriver-done")
        self.assertIn("modprobe panfrost failed", self.w.boot_log())

    def test_no_gpu_module_leaves_no_mark(self) -> None:
        # Built in (QEMU's), and the way back: the session waits for nothing.
        self.with_modules("")
        self.w.run(INITD + "/S03modules", "start")
        self.assertFalse((self.w.root / self.BOOT / "gpudriver").exists())

    def test_late_drivers_load_in_one_order(self) -> None:
        # Whatever the list's order: the touchscreen, the Wi-Fi slot's power, then the radios.
        self.with_modules("hci_uart rtw88_8821cs panfrost pwrseq_simple goodix_ts")
        self.w.write(self.CHIP, "0x07\n")
        self.w.run(self.D12, "start")
        self.wait_for(self.BOOT + "late-modules-done")
        self.assertEqual(self.modprobes(), ["goodix_ts", "pwrseq_simple", "rtw88_8821cs", "hci_uart"])
        self.assertNotIn(" failed", self.w.boot_log())

    def test_the_radios_wait_for_the_chip(self) -> None:
        # The 32 kHz clock Bluetooth needs comes with the power sequence, and the chip after it.
        self.with_modules(self.ARC_D)
        self.w.run(self.D12, "start")   # returns at once
        end = time.monotonic() + 20
        while "pwrseq_simple" not in self.modprobes():
            self.assertLess(time.monotonic(), end)
            time.sleep(0.02)
        time.sleep(0.5)
        self.assertEqual(self.modprobes(), ["goodix_ts", "pwrseq_simple"])
        self.w.write(self.CHIP, "0x07\n")
        self.wait_for(self.BOOT + "late-modules-done")
        self.assertEqual(self.modprobes()[2:], ["rtw88_8821cs", "hci_uart"])
        self.assertNotIn("no Wi-Fi chip", self.w.boot_log())

    def test_a_chip_that_never_comes_holds_the_radios_for_a_moment_only(self) -> None:
        self.with_modules(self.ARC_D)
        self.w.write("etc/thimsy/init.conf", "THIMSY_SDIO_WAIT_S=1\n")
        self.w.run(self.D12, "start")
        self.wait_for(self.BOOT + "late-modules-done")
        self.assertEqual(self.modprobes()[2:], ["rtw88_8821cs", "hci_uart"])
        self.assertIn("no Wi-Fi chip 1 s after its power sequence", self.w.boot_log())

    def test_radios_with_a_built_in_power_sequence_wait_for_nothing(self) -> None:
        # The way back, or another chip: no pwrseq module in the list. The default wait would be 3 s.
        self.with_modules("panfrost rtw88_8821cs hci_uart")
        self.w.run(self.D12, "start")
        self.wait_for(self.BOOT + "late-modules-done")
        self.assertEqual(self.modprobes(), ["rtw88_8821cs", "hci_uart"])
        self.assertNotIn("no Wi-Fi chip", self.w.boot_log())

    def test_late_drivers_load_at_the_lowest_priority(self) -> None:
        # BOOT-1500: through thimsy-readahead --run; the tests around this one have no such program, as an
        # older libthimsy, and load them all by themselves.
        write_lf(self.w.bin / "thimsy-readahead", '#!/bin/sh\necho "$1 ${2#"$THIMSY_ROOT"} ${3##*/} $4" >> '
                                                  '"$THIMSY_ROOT/idle"\nshift 2\nexec "$@"\n')
        os.chmod(str(self.w.bin / "thimsy-readahead"), 0o755)
        self.w.write(self.CHIP, "0x07\n")
        self.with_modules(self.ARC_D)
        self.w.run(self.D12, "start", env={"THIMSY_FAKE_FAIL": "rtw88_8821cs"})
        self.wait_for(self.BOOT + "late-modules-done")
        self.assertEqual(self.w.read("idle").splitlines(), ["--run /%slate-modules-wanted modprobe %s" % (self.BOOT, m)
                                                            for m in self.ARC_D.split()[1:]])
        self.assertIn("modprobe rtw88_8821cs failed", self.w.boot_log())   # its answer still comes back

    def test_a_late_driver_that_does_not_load_is_said(self) -> None:
        # The touchscreen's too: the radios load all the same, and the mark comes.
        self.w.write(self.CHIP, "0x07\n")
        self.with_modules(self.ARC_D)
        self.w.run(self.D12, "start", env={"THIMSY_FAKE_FAIL": "goodix_ts"})
        self.wait_for(self.BOOT + "late-modules-done")
        self.assertIn("modprobe goodix_ts failed", self.w.boot_log())
        self.assertEqual(self.modprobes()[-1], "hci_uart")

    def test_a_late_driver_that_hangs_leaves_no_mark(self) -> None:
        # What keeps an update from being kept (the session's Update module).
        self.w.write(".hold-hci_uart", "")
        self.w.write(self.CHIP, "0x07\n")
        self.with_modules(self.ARC_D)
        self.w.run(self.D12, "start")
        end = time.monotonic() + 20
        while "rtw88_8821cs" not in self.modprobes():
            self.assertLess(time.monotonic(), end)
            time.sleep(0.02)
        time.sleep(0.5)
        self.assertFalse((self.w.root / self.BOOT / "late-modules-done").exists())
        (self.w.root / ".hold-hci_uart").unlink()
        self.wait_for(self.BOOT + "late-modules-done")

    def test_no_late_driver_leaves_no_mark(self) -> None:
        # btrfs: a file system, though bt* are Bluetooth drivers. The RG ARC-S's list is panfrost alone.
        self.with_modules("panfrost btrfs")
        self.w.run(INITD + "/S03modules", "start")
        self.w.run(self.D12, "start")
        self.wait_for(self.BOOT + "gpudriver-done")
        self.assertEqual(sorted(self.modprobes()), ["btrfs", "panfrost"])
        self.assertFalse((self.w.root / self.BOOT / "late-modules").exists())
        self.assertFalse((self.w.root / self.BOOT / "late-modules-done").exists())

    def stub_deferred(self) -> None:
        # Each writes its name, and "early" when the radios' modules are not loaded yet.
        d = self.w.root / INITD / "deferred"
        for p in d.glob("D*"):
            p.unlink()
        for name in ("D05family", "D20sound", "D30net", "D35bluetooth"):
            write_lf(d / name, '#!/bin/sh\n'
                     'e=\n[ -e "$THIMSY_ROOT/run/thimsy/boot/late-modules-done" ] || e=" early"\n'
                     'echo "${0##*/}$e" >> "$THIMSY_ROOT/order"\n')
            os.chmod(str(d / name), 0o755)

    def test_rcd_waits_for_the_radio_modules_before_d30net(self) -> None:
        self.stub_deferred()
        self.w.write(self.BOOT + "late-modules", "2.08\n")

        def loaded() -> None:   # a moment after rcD asked for them
            self.wait_for(self.BOOT + "late-modules-wanted")
            time.sleep(0.3)
            self.w.write(self.BOOT + "late-modules-done", "2.94\n")

        timer = threading.Thread(target=loaded)
        timer.start()
        try:
            self.w.run(INITD + "/rcD", "start")
        finally:
            timer.join()
        order = self.w.read("order").splitlines()
        self.assertEqual([o.split()[0] for o in order], ["D05family", "D20sound", "D30net", "D35bluetooth"])
        self.assertEqual(order[2:], ["D30net", "D35bluetooth"])   # neither was early
        self.assertNotIn("still loading", self.w.boot_log())
        # What thimsy-readahead --run looks for: the drivers have the usual priority from here on.
        self.assertTrue((self.w.root / self.BOOT / "late-modules-wanted").exists())

    def menu_world(self, first_frame: str = "1") -> None:
        # Each deferred script writes its name, and " held" once the menu is there.
        d = self.w.root / INITD / "deferred"
        for p in d.glob("D*"):
            p.unlink()
        for name in ("D05family", "D10cards", "D15swap", "D20sound", "D30net", "D60firstboot"):
            write_lf(d / name, '#!/bin/sh\ne=\n[ ! -e "$THIMSY_ROOT/%s" ] || e=" held"\n'
                               'echo "${0##*/}$e" >> "$THIMSY_ROOT/order"\n' % self.MENU)
            os.chmod(str(d / name), 0o755)
        self.w.write("run/thimsy/props/sys.thimsy.nano.first_frame", first_frame)
        (self.w.root / self.BOOT).mkdir(parents=True, exist_ok=True)

    MENU = "run/thimsy/props/sys.thimsy.nano.menu_shown"

    def test_rcd_holds_what_the_menu_does_not_need(self) -> None:
        # BOOT-1500: the family's service, the drives and the sound at once, the rest when the menu shows.
        self.menu_world()
        order = self.w.root / "order"

        def menu() -> None:   # it shows once the three have run, or never
            end = time.monotonic() + 25
            while time.monotonic() < end:
                if order.exists() and "D20sound" in order.read_text():
                    time.sleep(0.3)   # for what should have waited to give itself away
                    self.w.write(self.MENU, "1")
                    return
                time.sleep(0.02)

        t = threading.Thread(target=menu)
        t.start()
        try:
            self.w.run(INITD + "/rcD", "start")
        finally:
            t.join()
        self.assertEqual(self.w.read("order").splitlines(),
                         ["D05family", "D10cards", "D20sound", "D15swap held", "D30net held", "D60firstboot held"])
        self.assertTrue((self.w.root / self.BOOT / "menu-wait-done").exists())   # boot_times.py's row
        self.assertTrue((self.w.root / self.BOOT / "deferred-done").exists())
        self.assertNotIn("no menu", self.w.boot_log())

    def test_rcd_goes_on_when_the_menu_never_shows(self) -> None:
        self.menu_world()
        self.w.write("etc/thimsy/init.conf", "THIMSY_MENU_WAIT_S=1\n")
        self.w.run(INITD + "/rcD", "start")
        self.assertEqual(self.w.read("order").splitlines(),
                         ["D05family", "D10cards", "D20sound", "D15swap", "D30net", "D60firstboot"])
        self.assertIn("no menu after 1 s", self.w.boot_log())
        self.assertTrue((self.w.root / self.BOOT / "deferred-done").exists())

    def test_rcd_does_not_wait_for_a_menu_that_is_not_coming(self) -> None:
        # The session's fallback without a first frame (no Nano, a charge screen), and a menu there already.
        in_order = ["D05family", "D10cards", "D15swap", "D20sound", "D30net", "D60firstboot"]
        for first, menu in (("0", "0"), ("1", "1")):
            with self.subTest(first_frame=first, menu_shown=menu):
                self.menu_world(first)
                self.w.write(self.MENU, menu)
                self.w.write("order", "")
                self.w.run(INITD + "/rcD", "start")
                self.assertEqual([o.split()[0] for o in self.w.read("order").splitlines()], in_order)
                self.assertFalse((self.w.root / self.BOOT / "menu-wait-done").exists())   # no wait at all

    def test_rcd_does_not_wait_without_radio_modules(self) -> None:
        self.stub_deferred()
        self.w.run(INITD + "/rcD", "start")
        self.assertEqual(len(self.w.read("order").splitlines()), 4)
        self.assertNotIn("still loading", self.w.boot_log())   # what a wait here would end in

    def test_the_radio_scripts_wait_for_the_late_drivers_themselves(self) -> None:
        # Nano's switch, between the menu and the drivers: D35bluetooth would say "no Bluetooth" (3), and Nano
        # would turn the switch off. After rcD has given up nobody waits again.
        self.w.write(self.BOOT + "late-modules", "3.10\n")
        self.w.write("etc/thimsy/init.conf", "THIMSY_MODULES_WAIT_S=1\nTHIMSY_BT_WAIT_S=0\n")
        self.w.write("run/thimsy/props/ro/ro.thimsy.device.bluetooth", "true\n")
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.wifi.enabled=1\npersist.thimsy.bluetooth.enabled=1\n")
        for script in ("D35bluetooth", "D30net"):
            with self.subTest(script=script):
                self.assertFalse((self.w.root / self.BOOT / "late-modules-given-up").exists())
                self.w.run(INITD + "/deferred/" + script, "start", check=False)
                self.assertIn(script + ": the late drivers are still loading after 1 s", self.w.boot_log())
                self.assertTrue((self.w.root / self.BOOT / "late-modules-given-up").exists())
                self.w.run(INITD + "/deferred/" + script, "start", check=False)
                self.assertEqual(self.w.boot_log().count("still loading"), 1)
                (self.w.root / self.BOOT / "late-modules-given-up").unlink()
                (self.w.root / "run/thimsy/log/boot.log").unlink()

    def test_rcd_goes_on_when_a_radio_module_hangs(self) -> None:
        self.stub_deferred()
        self.w.write("etc/thimsy/init.conf", "THIMSY_MODULES_WAIT_S=1\n")
        self.w.write(self.BOOT + "late-modules", "2.08\n")
        self.w.run(INITD + "/rcD", "start")
        self.assertEqual(self.w.read("order").splitlines()[2:], ["D30net early", "D35bluetooth early"])
        self.assertEqual(self.w.boot_log().count("still loading after 1 s"), 1)   # one wait, not one a script
        self.assertTrue((self.w.root / self.BOOT / "deferred-done").exists())

    @unittest.skipUnless(os.name == "posix", "signals a real process")
    def test_s02padd_stop(self) -> None:
        for comm, killed in (("thimsy-padd", True), ("sleep", False)):
            with self.subTest(comm=comm):
                proc = subprocess.Popen(["sleep", "60"])
                try:
                    self.w.write("proc/%d/comm" % proc.pid, comm + "\n")
                    self.w.write("run/thimsy/padd.pid", "%d\n" % proc.pid)
                    self.w.run(INITD + "/S01padd", "stop")
                    if killed:
                        self.assertEqual(proc.wait(timeout=10), -15)
                        self.assertIn("stopped thimsy-padd", self.w.boot_log())
                    else:
                        time.sleep(0.2)
                        self.assertIsNone(proc.poll(), "a process that is not thimsy-padd was signalled")
                        self.assertIn("thimsy-padd is not running", self.w.boot_log())
                    self.assertFalse((self.w.root / "run/thimsy/padd.pid").exists())
                finally:
                    if proc.poll() is None:
                        proc.kill()
                        proc.wait()
        # No pid file at all: nothing to do, and no error.
        self.w.run(INITD + "/S01padd", "stop")

    def test_fixedperf_actions(self) -> None:
        # Run as Nano's control keys run it: sh hook fixedperf-on|off (G9-13).
        hook = "usr/share/thimsy/family/rk3566/hook"
        cpu = "sys/devices/system/cpu/cpufreq/policy0/scaling_governor"
        gpu = "sys/class/devfreq/fde60000.gpu/governor"
        self.w.run(hook, "fixedperf-on")
        self.assertEqual(self.w.read(cpu).strip(), "performance")
        self.assertEqual(self.w.read(gpu).strip(), "performance")
        self.w.run(hook, "fixedperf-off")
        self.assertEqual(self.w.read(cpu).strip(), "schedutil")
        self.assertEqual(self.w.read(gpu).strip(), "simple_ondemand")
        # Missing or read-only files are skipped, and the hook still succeeds.
        (self.w.root / gpu).unlink()
        (self.w.root / cpu).chmod(0o444)
        try:
            r = self.w.run(hook, "fixedperf-on")
            self.assertEqual(r.returncode, 0)
            self.assertEqual(r.stderr, b"")
            if os.name == "posix" and os.geteuid() != 0:
                self.assertEqual(self.w.read(cpu).strip(), "schedutil")
        finally:
            (self.w.root / cpu).chmod(0o644)
        # The control-key table names exactly these two actions.
        table = (LINUX.parent / "tools" / "nano-tree" / "control-keys.json")
        if table.is_file():
            routes = {r.get("route") for r in json.loads(table.read_text(encoding="utf-8"))["rows"]}
            self.assertLessEqual({"hook:fixedperf-on", "hook:fixedperf-off"}, routes)

    def test_d10cards_says_when_all_is_sent(self) -> None:
        self.w.standard()
        self.w.run(INITD + "/deferred/D10cards", "start")
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "thimsy-prop"],
                         [["set", "sys.thimsy.boot.cards_sent", "1"]])

    def test_d10cards_skips_the_emmc(self) -> None:
        self.w.standard()
        self.w.run(INITD + "/deferred/D10cards", "start")
        for name in ("mmcblk0", "mmcblk0p1", "mmcblk0p7"):
            self.assertNotEqual(self.w.read("sys/class/block/%s/uevent" % name), "add\n", name)
        for name in ("mmcblk1", "mmcblk1p4", "mmcblk2", "mmcblk2p4"):
            self.assertEqual(self.w.read("sys/class/block/%s/uevent" % name), "add\n", name)

    @needs_links
    def test_rcs_runs_s_scripts_in_order(self) -> None:
        self.w.standard()
        self.w.mounted_root("179:19")
        shutil.rmtree(str(self.w.root / "run"))
        (self.w.root / "run").mkdir()
        self.w.run(INITD + "/rcS", env={"THIMSY_FAKE_FAMILY": "rk3566"})
        marks = sorted(p.name for p in (self.w.root / "run/thimsy/boot").iterdir())
        self.assertEqual(marks, ["lang", "rcs-done", "s00-done", "s00-mounts", "s01-done", "s03-done",
                                 "s04-done", "status"])
        self.assertIn("thimsy: rcS done", self.w.read("dev/kmsg"))
        tools = [c["tool"] for c in self.w.calls()]
        self.assertLess(tools.index("mount"), tools.index("thimsy-prop"))
        self.assertTrue((self.w.root / "run/thimsy/padd.pid").exists())
        self.assertEqual(self.w.read("run/thimsy/family"), "rk3566\n")


# --- D50ssh, ssh-gate, thimsy-ssh-passwd ------------------------------------------

D50SSH = LINUX / "board/common/rootfs-overlay" / INITD / "deferred/D50ssh"
GATE_REL = "usr/libexec/thimsy/ssh-gate"
PASSWD_REL = "usr/sbin/thimsy-ssh-passwd"
HOST_KEY = "/storage/.config/thimsy/ssh/dropbear_ed25519_host_key"
HASH_REL = "storage/.config/thimsy/ssh/root.hash"
SHADOW_REL = "run/thimsy/ssh/shadow"
IMAGE_SHADOW = ("root:*:19000:0:99999:7:::\n"
                "daemon:*:10933:0:99999:7:::\n"
                "nobody:*:10933:0:99999:7:::\n")


def default_hash() -> str:
    for line in D50SSH.read_text(encoding="utf-8").splitlines():
        if line.startswith("DEFAULT_HASH="):
            return line.split("=", 1)[1].strip("'")
    raise AssertionError("D50ssh has no DEFAULT_HASH")


class TestSshStatic(unittest.TestCase):
    """OA-3 on the image: the BusyBox applets, no key-only -s, the default password's hash."""

    def test_default_hash_is_thimsy(self) -> None:
        h = default_hash()
        self.assertTrue(h.startswith("$6$"), h)
        self.assertEqual(sha512_crypt("thimsy", h), h)
        # the password's text is in comments only, never in code
        for f in (D50SSH, LINUX / "board/common/rootfs-overlay" / PASSWD_REL,
                  LINUX / "board/common/rootfs-overlay" / GATE_REL):
            for line in f.read_text(encoding="utf-8").splitlines():
                code, _ = check_rcs.split_comment(line)
                self.assertNotRegex(code, r"""(?:^|[\s'"=])thimsy(?:$|[\s'"])""", f)

    def test_sha512_crypt_matches_the_specification(self) -> None:
        # Drepper's own test vectors.
        self.assertEqual(
            sha512_crypt("Hello world!", "$6$saltstring"),
            "$6$saltstring$svn8UoSVapNtMuq1ukKS4tPQd8iKwSMHWjl/O817G3uBnIFNjnQJuesI68u4OTLi"
            "BFdcbYEdFCoEOfaS35inz1")
        self.assertEqual(
            sha512_crypt("Hello world!", "$6$rounds=10000$saltstringsaltstring"),
            "$6$rounds=10000$saltstringsaltst$OW1/O6BYHV6BcXZu8QVeXbDWra3Oeqh0sbHbbMCVNSnCM/"
            "UrjmM0Dp8vOuZeHBy/YTBmSK6H9qs/y3RnOaw5v.")

    def test_dropbear_never_key_only(self) -> None:
        """OA-3 drops -s: password logins work in every build."""
        for line in D50SSH.read_text(encoding="utf-8").splitlines():
            code, _ = check_rcs.split_comment(line)
            if "$DROPBEAR" in code:
                self.assertNotRegex(code, r"(?:^|\s)-[a-zA-Z]*s\b", code)
                self.assertNotIn("opts", code)

    def test_busybox_applets(self) -> None:
        bb = (LINUX / "board/common/busybox.fragment").read_text(encoding="utf-8")
        for opt in ("CONFIG_TCPSVD=y", "CONFIG_FEATURE_IPV6=y", "CONFIG_CRYPTPW=y",
                    "CONFIG_USE_BB_CRYPT=y", "CONFIG_USE_BB_CRYPT_SHA=y", "CONFIG_STTY=y",
                    "CONFIG_MV=y", "CONFIG_CP=y", "CONFIG_FSYNC=y",
                    "CONFIG_READLINK=y", "CONFIG_TAIL=y"):
            self.assertIn(opt, bb.splitlines())
        # Other packages' programs: sh would run BusyBox's in their place (FEATURE_SH_STANDALONE).
        for opt in ("FLOCK", "CHATTR", "MKSWAP", "SWAPON", "SWAPOFF", "SETSID", "DMESG", "FSCK"):
            self.assertIn("# CONFIG_%s is not set" % opt, bb.splitlines())

    def test_helpers_checked(self) -> None:
        # The network's helpers (NET-WIFI, CU-FIRST-BOOT-9) too. test_permissions_and_getty makes them executable.
        # S00devlog (CU-FIRST-BOOT-17) is the development images' own.
        net = ("usr/share/thimsy/net/wpa-action", "usr/share/thimsy/net/udhcpc.script",
               "usr/share/thimsy/net/wired-action")
        self.assertEqual(sorted(check_rcs.HELPERS),
                         sorted(["board/common/rootfs-overlay/" + r for r in (GATE_REL, PASSWD_REL) + net]
                                + ["board/common/rootfs-overlay-dev/etc/init.d/S00devlog"]))
        # The programs run by hand need no init library, and are checked as scripts all the same.
        self.assertEqual(check_rcs.TOOLS, ["board/common/rootfs-overlay-dev/usr/bin/thimsy-bus-check",
                                           "board/common/rootfs-overlay-dev/usr/bin/thimsy-sleep-test"])
        roles = check_rcs.scripts(LINUX)
        self.assertEqual(roles["tool"], [LINUX / t for t in check_rcs.TOOLS])
        for t in check_rcs.TOOLS:
            self.assertIn(LINUX / t, check_rcs.executables(LINUX, roles))
            self.assertIn(LINUX / t, check_rcs.all_scripts(LINUX, roles))
        self.assertIn("tcpsvd", check_rcs.FORBIDDEN_SYNC)
        self.assertIn("TCPSVD", check_rcs.FORBIDDEN_SYNC_VARS)

    def test_dropbear_in_every_image(self) -> None:
        user = (LINUX / "configs/fragments/userland.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_DROPBEAR=y", user.splitlines())


@needs_sh
class TestD50Ssh(WorldCase):
    """OA-3: SSH follows ro.thimsy.build.type and persist.thimsy.ssh.enabled (dev on, release off
    by default); tcpsvd runs dropbear -i per connection, behind ssh-gate; while it runs,
    /etc/shadow is bound from a copy with root's hash (ssh/root.hash, else "thimsy" in dev images
    and a locked password in release images: CU-FIRST-IMAGE-8). The cases here have a key of the
    user's own unless they say otherwise."""

    D50 = INITD + "/deferred/D50ssh"
    KEYS_REL = "storage/.config/thimsy/home/root/.ssh/authorized_keys"
    LOCKED = "root:*:19000:0:99999:7:::"

    def setUp(self) -> None:
        super().setUp()
        self.w.write(self.KEYS_REL, "ssh-ed25519 AAAAC3Nz test\n")
        self.w.write("etc/shadow", IMAGE_SHADOW)
        (self.w.root / "run/thimsy/log").mkdir(parents=True, exist_ok=True)
        self.dropbear = posix(self.w.bin / "dropbear")

    def props(self, **keys: Optional[str]) -> None:
        lines = ["persist.thimsy.ssh.%s=%s\n" % (k, v) for k, v in keys.items() if v is not None]
        p = self.w.root / "storage/.config/thimsy/persist.props"
        if lines:
            self.w.write("storage/.config/thimsy/persist.props", "".join(lines))
        elif p.exists():
            p.unlink()

    def build(self, build_type: Optional[str]) -> None:
        p = self.w.root / "usr/share/thimsy/build.props"
        if build_type is None:
            if p.exists():
                p.unlink()
        else:
            self.w.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=%s\n" % build_type)

    def start(self, build_type: Optional[str], ssh: Optional[str],
              any_network: Optional[str] = None) -> List[List[str]]:
        self.build(build_type)
        self.props(enabled=ssh, any_network=any_network)
        self.w.clear_calls()
        self.w.run(self.D50, "start")
        return [c["args"] for c in self.w.calls() if c["tool"] == "tcpsvd"]

    def lan(self, addr: str = "0.0.0.0") -> List[str]:
        return ["-c", "10", addr, "22", "/" + GATE_REL, self.dropbear, "-i", "-r", HOST_KEY]

    def shadow(self) -> str:
        return self.w.read(SHADOW_REL)

    def test_policy(self) -> None:
        for build_type, ssh, on in (
                ("dev", None, True),
                ("dev", "1", True),
                ("dev", "0", False),
                ("release", None, False),
                ("release", "0", False),
                ("release", "1", True),
                (None, None, False),                    # no build.props: as release
                (None, "1", True)):
            with self.subTest(build_type=build_type, ssh=ssh):
                self.assertEqual(self.start(build_type, ssh), [self.lan()] if on else [])
                if not on:
                    self.assertEqual([c for c in self.w.calls() if c["tool"] == "mount"], [])

    def test_lan_only_unless_any_network(self) -> None:
        """Any network still runs the gate (THIMSY_SSH_REACH=any drops only the ranges), so the
        debugging rules hold there too (parity-14)."""
        for any_network in (None, "0", "1"):
            with self.subTest(any_network=any_network):
                self.assertEqual(self.start("release", "1", any_network), [self.lan()])
                self.assertIn("%s network" % ("any" if any_network == "1" else "lan"),
                              self.w.boot_log())
        d50 = (self.w.root / self.D50).read_text(encoding="utf-8")
        self.assertIn('THIMSY_SSH_REACH=$reach "$TCPSVD"', d50)
        # The sftp server ends a session at a file name its locale cannot write, and dropbear hands on
        # LANG alone: a UTF-8 locale the image has.
        lang = re.search(r'LANG=(\S+) THIMSY_SSH_REACH=', d50).group(1)
        locales = (LINUX / "configs/fragments/features/locales.fragment").read_text(encoding="utf-8")
        self.assertRegex(locales, r'(?m)^BR2_GENERATE_LOCALE="([^"]* )?%s[ "]' % re.escape(lang))
        self.assertTrue(lang.endswith(".UTF-8"))

    def test_usb_debugging_alone_starts_ssh(self) -> None:
        """Parity-14: persist.thimsy.usb.debug=1 starts SSH on a release build with Wireless
        Debugging off; with both off, start does nothing."""
        self.build("release")
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.ssh.enabled=0\npersist.thimsy.usb.debug=1\n")
        self.w.clear_calls()
        self.w.run(self.D50, "start")
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "tcpsvd"], [self.lan()])
        self.w.run(self.D50, "stop")
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.ssh.enabled=0\npersist.thimsy.usb.debug=0\n")
        self.w.clear_calls()
        r = self.w.run(self.D50, "start", check=False)
        self.assertEqual(r.returncode, 0)
        self.assertEqual([c for c in self.w.calls() if c["tool"] == "tcpsvd"], [])

    def test_listens_on_ipv6_when_the_kernel_has_it(self) -> None:
        self.w.write("proc/net/if_inet6", "00000000000000000000000000000001 01 80 10 80 lo\n")
        self.assertEqual(self.start("dev", None), [self.lan("::")])

    def test_never_key_only(self) -> None:
        for build_type in ("dev", "release"):
            with self.subTest(build_type=build_type):
                for args in self.start(build_type, "1"):
                    self.assertNotIn("-s", args)

    def refused(self, build_type: Optional[str] = "release") -> None:
        """A start with SSH on that is refused: no listener, no shadow, a warning, exit 1."""
        self.build(build_type)
        self.props(enabled="1")
        self.w.write("dev/kmsg", "")
        self.w.clear_calls()
        r = self.w.run(self.D50, "start", check=False)
        self.assertEqual(r.returncode, 1)
        self.assertEqual([c for c in self.w.calls() if c["tool"] == "tcpsvd"], [])
        self.assertFalse((self.w.root / SHADOW_REL).exists())
        self.assertIn("no SSH password and no key", self.w.read("dev/kmsg"))

    def test_release_with_only_a_key_locks_the_password(self) -> None:
        """CU-FIRST-IMAGE-8: the published password worked here, because the key counted as the
        user's credential and the missing hash still meant "thimsy"."""
        for build_type in ("release", None):
            with self.subTest(build_type=build_type):
                self.assertEqual(self.start(build_type, "1"), [self.lan()])
                self.assertEqual(self.shadow().splitlines()[0], self.LOCKED)
                self.assertNotIn(default_hash(), self.shadow())

    def test_release_without_a_credential_does_not_start(self) -> None:
        (self.w.root / self.KEYS_REL).unlink()
        for build_type in ("release", None):
            with self.subTest(build_type=build_type):
                self.refused(build_type)

    def test_release_usb_debugging_without_a_credential_does_not_start(self) -> None:
        (self.w.root / self.KEYS_REL).unlink()
        self.build("release")
        self.w.write("storage/.config/thimsy/persist.props", "persist.thimsy.usb.debug=1\n")
        self.w.clear_calls()
        r = self.w.run(self.D50, "start", check=False)
        self.assertEqual(r.returncode, 1)
        self.assertEqual([c for c in self.w.calls() if c["tool"] == "tcpsvd"], [])

    def test_a_key_file_with_no_key_is_no_credential(self) -> None:
        for text in ("", "\n \n", "# a comment\n\n  # another\n"):
            with self.subTest(text=text):
                self.w.write(self.KEYS_REL, text)
                self.refused()

    def test_a_key_on_the_last_line_without_newline_counts(self) -> None:
        self.w.write(self.KEYS_REL, "# mine\nssh-ed25519 AAAAC3Nz last")
        self.assertEqual(self.start("release", "1"), [self.lan()])

    @needs_links
    def test_a_linked_key_file_is_no_credential(self) -> None:
        keys = self.w.root / self.KEYS_REL
        elsewhere = self.w.root / "storage/emulated/0/keys"
        elsewhere.parent.mkdir(parents=True, exist_ok=True)
        elsewhere.write_text("ssh-ed25519 AAAAC3Nz planted\n", encoding="utf-8")
        keys.unlink()
        os.symlink(str(elsewhere), str(keys))
        self.refused()

    def test_the_published_hash_stored_is_no_credential(self) -> None:
        self.w.write(HASH_REL, default_hash() + "\n")
        self.start("release", "1")
        self.assertEqual(self.shadow().splitlines()[0], self.LOCKED)   # with a key: locked
        (self.w.root / SHADOW_REL).unlink()
        (self.w.root / self.KEYS_REL).unlink()
        self.refused()

    def test_release_with_only_a_password_starts(self) -> None:
        (self.w.root / self.KEYS_REL).unlink()
        h = sha512_crypt("mine", "$6$s4")
        self.w.write(HASH_REL, h + "\n")
        self.assertEqual(self.start("release", "1"), [self.lan()])
        self.assertEqual(self.shadow().splitlines()[0], "root:%s:19000:0:99999:7:::" % h)

    def test_dev_image_without_a_credential_starts_on_the_default(self) -> None:
        (self.w.root / self.KEYS_REL).unlink()
        self.assertEqual(self.start("dev", None), [self.lan()])
        self.assertEqual(self.shadow().splitlines()[0],
                         "root:%s:19000:0:99999:7:::" % default_hash())

    def test_a_refused_start_unbinds_an_old_shadow(self) -> None:
        self.start("release", "1")
        (self.w.root / self.KEYS_REL).unlink()
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n"
                     "tmpfs /etc/shadow tmpfs rw 0 0\n")
        self.refused()
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "umount"],
                         [["/etc/shadow"]])

    def test_default_password_in_the_bound_shadow(self) -> None:
        self.start("dev", "1")
        lines = self.shadow().splitlines()
        self.assertEqual(lines[0], "root:%s:19000:0:99999:7:::" % default_hash())
        self.assertEqual(lines[1:], IMAGE_SHADOW.splitlines()[1:])
        binds = [c["args"] for c in self.w.calls() if c["tool"] == "mount" and "--bind" in c["args"]]
        self.assertIn(["--bind", "/" + SHADOW_REL, "/etc/shadow"], binds)
        # the image's own file is never written
        self.assertEqual(self.w.read("etc/shadow"), IMAGE_SHADOW)
        if os.name != "nt":
            self.assertEqual((self.w.root / SHADOW_REL).stat().st_mode & 0o777, 0o600)
            self.assertEqual((self.w.root / "run/thimsy/ssh").stat().st_mode & 0o777, 0o700)

    def test_users_hash_from_the_data_partition(self) -> None:
        h = sha512_crypt("correct horse", "$6$usersalt")
        self.w.write(HASH_REL, h + "\n")
        self.start("release", "1")
        self.assertEqual(self.shadow().splitlines()[0], "root:%s:19000:0:99999:7:::" % h)
        self.assertNotIn("correct horse", self.shadow())

    def test_a_bad_hash_locks_the_password(self) -> None:
        for text in ("not a hash\n", "$6$salt$abc:0:0\n", "", "$6$\n", "plain$6$x$y\n"):
            with self.subTest(text=text):
                self.w.write(HASH_REL, text)
                self.w.write("dev/kmsg", "")
                self.start("release", "1")
                self.assertEqual(self.shadow().splitlines()[0], "root:*:19000:0:99999:7:::")
                self.assertIn("password logins are off", self.w.read("dev/kmsg"))

    @needs_links
    def test_a_hash_file_that_is_a_link_locks_the_password(self) -> None:
        target = self.w.root / "storage/emulated/0/hash"
        target.parent.mkdir(parents=True)
        target.write_text(sha512_crypt("x", "$6$s") + "\n", encoding="utf-8")
        (self.w.root / HASH_REL).parent.mkdir(parents=True, exist_ok=True)
        os.symlink(str(target), str(self.w.root / HASH_REL))
        self.start("release", "1")
        self.assertEqual(self.shadow().splitlines()[0], "root:*:19000:0:99999:7:::")
        self.assertIn("is a link", self.w.read("dev/kmsg"))

    # The host key's folder is in the config folder too: a link nano planted there would take the key
    # (and the chmod) where it leads, so SSH stays off and nothing is made.
    @needs_links
    def test_a_link_for_the_ssh_folder_keeps_ssh_off(self) -> None:
        self.build("release")
        self.props(enabled="1")
        other = self.w.root / "storage/elsewhere"
        other.mkdir(parents=True)
        os.chmod(str(other), 0o755)
        os.symlink(posix(other), str(self.w.root / "storage/.config/thimsy/ssh"))
        self.w.clear_calls()
        r = self.w.run(self.D50, "start", check=False)
        self.assertEqual(r.returncode, 1)
        self.assertIn("/storage/.config/thimsy/ssh is not root's own folder: SSH is off", self.w.boot_log())
        self.assertEqual(os.listdir(str(other)), [])
        self.assertEqual(other.stat().st_mode & 0o777, 0o755)
        self.assertEqual([c["tool"] for c in self.w.calls()
                          if c["tool"] in ("dropbearkey", "tcpsvd", "mount")], [])
        self.assertFalse((self.w.root / SHADOW_REL).exists())

    def test_a_shadow_without_root_gets_one(self) -> None:
        self.w.write("etc/shadow", "nobody:*:10933:0:99999:7:::")  # and no final newline
        self.start("dev", None)
        self.assertEqual(self.shadow(), "nobody:*:10933:0:99999:7:::\nroot:%s::0:99999:7:::\n"
                         % default_hash())

    def test_shadow_already_bound_is_rewritten_not_bound_again(self) -> None:
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n"
                     "tmpfs /etc/shadow tmpfs rw 0 0\n")
        self.start("release", "1")
        self.assertEqual([c for c in self.w.calls() if c["tool"] == "mount"
                          and "/etc/shadow" in c["args"]], [])
        self.assertEqual(self.shadow().splitlines()[0], self.LOCKED)

    def test_roots_home_bound_when_turned_on_after_boot(self) -> None:
        """A release build with SSH off at boot left /root unbound; turning SSH on binds it, so
        authorized_keys works."""
        self.start("release", "1")
        binds = [c["args"][-2:] for c in self.w.calls() if c["tool"] == "mount"
                 and "--bind" in c["args"]]
        self.assertIn(["/storage/.config/thimsy/home/root", "/root"], binds)
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n"
                     "/dev/mmcblk1p4 /root ext4 rw 0 0\n")
        self.start("release", "1")
        binds = [c["args"][-1] for c in self.w.calls() if c["tool"] == "mount"
                 and "--bind" in c["args"]]
        self.assertNotIn("/root", binds)

    def test_host_key_made_once(self) -> None:
        self.start("dev", None)
        keys = [c for c in self.w.calls() if c["tool"] == "dropbearkey"]
        self.assertEqual(len(keys), 1)
        self.assertTrue((self.w.root / HOST_KEY.lstrip("/")).is_file())
        self.start("dev", None)
        self.assertEqual([c for c in self.w.calls() if c["tool"] == "dropbearkey"], [])

    def test_without_tcpsvd(self) -> None:
        if shutil.which("tcpsvd"):
            self.skipTest("this host has a tcpsvd on PATH")
        (self.w.bin / "tcpsvd").unlink()
        self.build("dev")
        self.props()
        r = self.w.run(self.D50, "start", check=False)
        self.assertEqual(r.returncode, 1)
        self.assertIn("tcpsvd is not on this image", self.w.read("dev/kmsg"))

    def test_stop_unbinds_the_shadow(self) -> None:
        self.start("release", "1")
        self.assertTrue((self.w.root / SHADOW_REL).exists())
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n"
                     "tmpfs /etc/shadow tmpfs rw 0 0\n")
        self.w.clear_calls()
        self.w.run(self.D50, "stop")
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "umount"],
                         [["/etc/shadow"]])
        self.assertFalse((self.w.root / SHADOW_REL).exists())

    def test_tcpsvd_that_cannot_listen_fails_and_undoes_the_shadow(self) -> None:
        self.build("release")
        self.props(enabled="1")
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n"
                     "tmpfs /etc/shadow tmpfs rw 0 0\n")
        self.w.clear_calls()
        r = self.w.run(self.D50, "start", check=False, env={"THIMSY_FAKE_FAIL": "tcpsvd"})
        self.assertEqual(r.returncode, 1)
        self.assertIn("tcpsvd exited (1)", self.w.read("dev/kmsg"))
        self.assertNotIn("SSH on", self.w.boot_log())
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "umount"],
                         [["/etc/shadow"]])
        self.assertFalse((self.w.root / SHADOW_REL).exists())
        self.assertFalse((self.w.root / "run/thimsy/ssh/tcpsvd.pid").exists())

    def test_a_failed_unbind_keeps_the_bound_file_current(self) -> None:
        """If stop cannot unbind, the bound file stays, so a later start's hash reaches the
        live /etc/shadow."""
        self.start("release", "1")
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n"
                     "tmpfs /etc/shadow tmpfs rw 0 0\n")
        self.w.run(self.D50, "stop", env={"THIMSY_FAKE_FAIL": "umount"})
        self.assertIn("could not unbind /etc/shadow", self.w.read("dev/kmsg"))
        self.assertTrue((self.w.root / SHADOW_REL).exists())
        h = sha512_crypt("later", "$6$s3")
        self.w.write(HASH_REL, h + "\n")
        self.start("release", "1")
        self.assertEqual([c for c in self.w.calls() if c["tool"] == "mount"
                          and "/etc/shadow" in c["args"]], [])
        self.assertEqual(self.shadow().splitlines()[0], "root:%s:19000:0:99999:7:::" % h)

    def test_stop_without_a_start(self) -> None:
        self.w.run(self.D50, "stop")
        self.assertEqual([c for c in self.w.calls() if c["tool"] in ("umount", "tcpsvd")], [])

    @unittest.skipUnless(os.name == "posix", "the shell's kill needs the processes' own pids")
    def test_stop_ends_tcpsvd_and_start_does_not_double_it(self) -> None:
        log = self.w.root / "term.log"
        script = 'trap \'echo tcpsvd >> "%s"; exit 0\' TERM; while :; do sleep 0.05; done' % (
            posix(log))
        proc = subprocess.Popen(SH + ["-c", script])
        try:
            time.sleep(0.3)
            self.w.write("run/thimsy/ssh/tcpsvd.pid", "%d\n" % proc.pid)
            self.w.write("proc/%d/comm" % proc.pid, "tcpsvd\n")
            self.assertEqual(self.start("dev", None), [])
            self.w.run(self.D50, "stop")
            proc.wait(timeout=10)
            self.assertEqual(log.read_text(encoding="utf-8").split(), ["tcpsvd"])
        finally:
            if proc.poll() is None:
                proc.kill()

    def test_password_action(self) -> None:
        h = sha512_crypt("new one", "$6$s2")
        # SSH off (no shadow bound): nothing is written.
        self.w.write(HASH_REL, h + "\n")
        self.w.run(self.D50, "password")
        self.assertFalse((self.w.root / SHADOW_REL).exists())
        # SSH on: the bound copy is rewritten in place.
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n"
                     "tmpfs /etc/shadow tmpfs rw 0 0\n")
        self.w.run(self.D50, "password")
        self.assertEqual(self.shadow().splitlines()[0], "root:%s:19000:0:99999:7:::" % h)

    def test_no_build_option_left(self) -> None:
        cfg = (LINUX / "package/thimsy-session/Config.in").read_text(encoding="utf-8")
        for sym in ("SSH_AT_BOOT", "SSH_PASSWORD"):
            self.assertNotIn(sym, cfg)
            for frag in (LINUX / "configs").rglob("*"):
                if frag.is_file():
                    self.assertNotIn(sym, frag.read_text(encoding="utf-8"), frag)


@needs_sh
class TestSshGate(WorldCase):
    """ssh-gate runs its program only for a peer on the local network (OA-3's ranges)."""

    ALLOWED = [
        "10.1.2.3:51000", "10.255.255.255:1", "172.16.0.1:2", "172.20.1.1:2", "172.31.255.255:2",
        "192.168.1.20:40000", "169.254.3.4:1",
        "[fd12:3456::1]:22", "[fc00::1]:22", "[fdff:ffff::9]:22",
        "[fe80::1%wlan0]:22", "[FE80::ABCD%wlan0]:22", "[febf::1]:22",
        "[::ffff:192.168.0.5]:22", "[::ffff:10.0.0.7]:22",
        "10.0.0.1", "192.168.4.4",                  # no port
    ]
    REFUSED = [
        "8.8.8.8:53", "1.10.0.1:1", "100.64.0.1:1", "11.0.0.1:1", "172.15.255.255:1",
        "172.32.0.1:1", "192.169.0.1:1", "192.16.8.1:1", "169.255.0.1:1", "0.0.0.0:1",
        "[2001:db8::1]:22", "[2a00:1450::5]:22", "[fec0::1]:22", "[fe7f::1]:22", "[fb00::1]:22",
        "[fc::1]:22", "[fe8::1]:22", "[::]:22", "[::ffff:8.8.8.8]:22", "[::2]:22",
        "8.8.8.8", "", "garbage", "[10.0.0.1]", "fe80::1",
    ]
    # The device itself (ROOT-ORDERS-7): loopback in each form, and each address it has (OWN_V4, OWN_V6).
    ITSELF = [
        "127.0.0.1:5", "127.0.0.1", "127.9.8.7:5", "[::1]:22", "[::ffff:127.0.0.1]:22",
        "192.168.1.5:40000", "192.168.1.5", "10.73.0.1:51000", "[::ffff:192.168.1.5]:40000",
        "[fe80::aabb:ccff:fe01:203%wlan0]:40000", "[FE80::AABB:CCFF:FE01:203%wlan0]:40000",
        "[fd12:3456::1:5]:40000",
    ]
    # /proc/net/fib_trie and if_inet6 of a device on 192.168.1.5 with the USB cable on.
    OWN_V4 = """Main:
  +-- 0.0.0.0/0 3 0 6
     |-- 192.168.1.0
        /24 link UNICAST
Local:
  +-- 0.0.0.0/0 3 0 6
     +-- 127.0.0.0/8 2 0 2
        |-- 127.0.0.0
           /8 host LOCAL
        |-- 127.0.0.1
           /32 host LOCAL
     |-- 10.73.0.1
        /32 host LOCAL
     +-- 192.168.1.0/24 2 0 2
        |-- 192.168.1.5
           /32 host LOCAL
        |-- 192.168.1.255
           /32 link BROADCAST
"""
    OWN_V6 = ("00000000000000000000000000000001 01 80 10 80       lo\n"
              "fe80000000000000aabbccfffe010203 02 40 20 80    wlan0\n"
              "fd123456000000000000000000010005 02 40 00 80    wlan0\n")

    def setUp(self) -> None:
        super().setUp()
        # Parity-14: Wireless Debugging on and the joined network trusted, so the
        # LAN ranges below are admitted; the parity-14 test turns each off.
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.ssh.enabled=1\npersist.thimsy.usb.debug=1\n")
        self.w.write("run/thimsy/props/sys.thimsy.ssh.wifi_trusted_now", "1")
        self.w.write("proc/net/fib_trie", self.OWN_V4)
        self.w.write("proc/net/if_inet6", self.OWN_V6)

    def gate(self, addr: Optional[str], local: Optional[str] = None,
             extra: Optional[Dict[str, str]] = None) -> bool:
        env = {"TCPREMOTEADDR": addr} if addr is not None else {}
        if local is not None:
            env["TCPLOCALADDR"] = local
        env.update(extra or {})
        e = self.w._env(env)
        if addr is None:
            e.pop("TCPREMOTEADDR", None)
        if local is None:
            e.pop("TCPLOCALADDR", None)
            if "TCPLOCALIP" not in (extra or {}):
                e.pop("TCPLOCALIP", None)
        self.w.clear_calls()
        r = subprocess.run(SH + [posix(self.w.root / GATE_REL), posix(self.w.bin / "dropbear"),
                                 "-i", "-r", "KEY"], env=e, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, timeout=60)
        ran = [c["args"] for c in self.w.calls() if c["tool"] == "dropbear"]
        if ran:
            self.assertEqual(r.returncode, 0)
            self.assertEqual(ran, [["-i", "-r", "KEY"]])
            return True
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertEqual(r.stdout, b"")  # nothing said to the peer
        return False

    def test_allowed(self) -> None:
        for addr in self.ALLOWED:
            with self.subTest(addr=addr):
                self.assertTrue(self.gate(addr))

    def test_refused(self) -> None:
        for addr in self.REFUSED + [None]:
            with self.subTest(addr=addr):
                self.assertFalse(self.gate(addr))

    def test_the_device_itself_is_refused(self) -> None:
        """A game or an app cannot log in as root from the inside, on any address of the device's,
        whatever the switches say."""
        for extra in ({}, {"THIMSY_SSH_REACH": "any"}):
            for addr in self.ITSELF:
                with self.subTest(addr=addr, extra=extra):
                    self.assertFalse(self.gate(addr, "192.168.1.5:22", extra))
        self.w.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=dev\n")
        self.w.write("storage/.config/thimsy/persist.props", "")
        self.assertFalse(self.gate("127.0.0.1:5"))
        # A neighbour whose address only starts as the device's does is admitted.
        self.assertTrue(self.gate("192.168.1.50:40000"))
        self.assertTrue(self.gate("192.168.1.255:40000"))   # there, but not the device's
        self.assertTrue(self.gate("[fd12:3456::1:6]:40000"))

    def test_without_the_devices_addresses_nobody_is_admitted(self) -> None:
        for gone, addr in (("fib_trie", "192.168.1.20:40000"), ("if_inet6", "[fd12:3456::1]:22")):
            with self.subTest(gone=gone):
                self.assertTrue(self.gate(addr))
                (self.w.root / "proc/net" / gone).unlink()
                self.assertFalse(self.gate(addr))

    def test_parity14_debugging_gates(self) -> None:
        # The cable's peer needs USB Debugging; a Wi-Fi peer needs Wireless
        # Debugging on a trusted network.
        cable = "10.73.0.1:22"
        self.assertTrue(self.gate("10.73.0.2:51000", cable))
        self.assertTrue(self.gate("[::ffff:10.73.0.2]:51000", "[::ffff:10.73.0.1]:22"))
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.ssh.enabled=1\npersist.thimsy.usb.debug=0\n")
        self.assertFalse(self.gate("10.73.0.2:51000", cable))
        self.assertTrue(self.gate("192.168.1.20:40000"))
        self.w.write("run/thimsy/props/sys.thimsy.ssh.wifi_trusted_now", "0")
        self.assertFalse(self.gate("192.168.1.20:40000"))
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.ssh.enabled=0\npersist.thimsy.usb.debug=0\n")
        self.w.write("run/thimsy/props/sys.thimsy.ssh.wifi_trusted_now", "1")
        self.assertFalse(self.gate("192.168.1.20:40000"))

    def test_the_cable_is_told_by_the_local_address(self) -> None:
        """A LAN host that took 10.73.0.2 reaches the device on its Wi-Fi address: USB Debugging
        alone does not admit it (parity-14, design section 3)."""
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.ssh.enabled=0\npersist.thimsy.usb.debug=1\n")
        self.assertTrue(self.gate("10.73.0.2:51000", "10.73.0.1:22"))
        self.assertTrue(self.gate("10.73.0.2:51000", None, {"TCPLOCALIP": "10.73.0.1"}))
        self.assertFalse(self.gate("10.73.0.2:51000", "192.168.1.5:22"))
        self.assertFalse(self.gate("10.73.0.2:51000", None, {"TCPLOCALIP": "192.168.1.5"}))
        self.assertFalse(self.gate("10.73.0.2:51000"))   # no local address: not the cable
        self.assertFalse(self.gate("192.168.1.20:40000", "192.168.1.5:22"))

    def test_dev_images_keep_the_ssh_default(self) -> None:
        """Dev images: an unset persist.thimsy.ssh.enabled is D50ssh's default, on; release
        images: off."""
        self.w.write("storage/.config/thimsy/persist.props", "persist.thimsy.usb.debug=0\n")
        self.w.write("run/thimsy/props/sys.thimsy.ssh.wifi_trusted_now", "0")
        self.w.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=dev\n")
        self.assertTrue(self.gate("192.168.1.20:40000", "192.168.1.5:22"))
        self.w.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=release\n")
        self.assertFalse(self.gate("192.168.1.20:40000", "192.168.1.5:22"))
        # Set by the user on a dev image: the per-network rule.
        self.w.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=dev\n")
        self.w.write("storage/.config/thimsy/persist.props", "persist.thimsy.ssh.enabled=1\n")
        self.assertFalse(self.gate("192.168.1.20:40000", "192.168.1.5:22"))
        self.w.write("storage/.config/thimsy/persist.props", "persist.thimsy.ssh.enabled=0\n")
        self.w.write("run/thimsy/props/sys.thimsy.ssh.wifi_trusted_now", "1")
        self.assertFalse(self.gate("192.168.1.20:40000", "192.168.1.5:22"))

    def test_any_network_keeps_the_debugging_rules(self) -> None:
        """persist.thimsy.ssh.any_network=1 (THIMSY_SSH_REACH=any) drops the ranges only: USB
        Debugging alone still refuses a peer that is not the cable's."""
        anyr = {"THIMSY_SSH_REACH": "any"}
        self.assertTrue(self.gate("8.8.8.8:53", "203.0.113.5:22", anyr))   # Wireless on, trusted
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.ssh.enabled=0\npersist.thimsy.usb.debug=1\n")
        self.assertFalse(self.gate("8.8.8.8:53", "203.0.113.5:22", anyr))
        self.assertTrue(self.gate("10.73.0.2:51000", "10.73.0.1:22", anyr))
        for bad in ("", "garbage", "[::]:22", "0.0.0.0:1"):
            with self.subTest(addr=bad):
                self.assertFalse(self.gate(bad, "203.0.113.5:22", anyr))

    def test_no_program(self) -> None:
        r = subprocess.run(SH + [posix(self.w.root / GATE_REL)],
                           env=self.w._env({"TCPREMOTEADDR": "10.0.0.1:1"}),
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60)
        self.assertEqual(r.returncode, 2)


@needs_sh
class TestSshPasswd(WorldCase):
    """thimsy-ssh-passwd keeps only a hash, 0600, on the data partition; --default removes it;
    SSH takes it at once when it runs."""

    def passwd(self, *args: str, stdin: bytes = b"", env: Optional[Dict[str, str]] = None,
               check: bool = True) -> subprocess.CompletedProcess:
        self.w.clear_calls()
        r = subprocess.run(SH + [posix(self.w.root / PASSWD_REL)] + list(args),
                           env=self.w._env(env), input=stdin, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, timeout=60)
        if check and r.returncode != 0:
            raise AssertionError("exit %d: %s" % (r.returncode, r.stderr.decode(errors="replace")))
        return r

    def stored(self) -> str:
        return self.w.read(HASH_REL)

    def test_sets_a_hash_never_the_text(self) -> None:
        self.passwd("--stdin", stdin=b"s3cret pass\n")
        self.assertEqual(self.stored(), sha512_crypt("s3cret pass", "$6$FakeSalt") + "\n")
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "cryptpw"],
                         [["-m", "sha512", "-S", default_hash().split("$")[2]], ["-m", "sha512"]])
        self.assertNotIn("s3cret", self.w.log.read_text(encoding="utf-8"))
        for f in (self.w.root / "storage").rglob("*"):
            if f.is_file():
                self.assertNotIn(b"s3cret", f.read_bytes(), f)
        self.assertFalse((self.w.root / (HASH_REL + ".new")).exists())
        if os.name != "nt":
            self.assertEqual((self.w.root / HASH_REL).stat().st_mode & 0o777, 0o600)
            self.assertEqual((self.w.root / HASH_REL).parent.stat().st_mode & 0o777, 0o700)

    def test_syncs_its_own_file_and_folder_only(self) -> None:
        """A plain sync waits for every drive: a copy to a slow card held the password up past the
        30 s Nano waits for it."""
        ssh = "/" + HASH_REL.rsplit("/", 1)[0]

        def synced() -> List[Any]:
            return [(c["tool"], c["args"]) for c in self.w.calls() if c["tool"] in ("sync", "fsync")]

        self.passwd("--stdin", stdin=b"first\n")
        self.assertEqual(synced(), [("fsync", ["/" + HASH_REL + ".new"]), ("fsync", [ssh])])
        old = self.stored()
        r = self.passwd("--stdin", stdin=b"second\n", env={"THIMSY_FAKE_FAIL": "fsync"}, check=False)
        self.assertNotEqual(r.returncode, 0)   # not on the disk: the old one stays
        self.assertEqual(self.stored(), old)
        self.passwd("--default")
        self.assertEqual(synced(), [("fsync", [ssh])])

    def test_last_line_without_newline(self) -> None:
        self.passwd("--stdin", stdin=b"no newline")
        self.assertEqual(self.stored(), sha512_crypt("no newline", "$6$FakeSalt") + "\n")

    def test_default_removes_the_hash(self) -> None:
        self.passwd("--stdin", stdin=b"abc\n")
        self.passwd("--default")
        self.assertFalse((self.w.root / HASH_REL).exists())
        self.passwd("--default")  # again: nothing to remove

    def test_refusals_change_nothing(self) -> None:
        self.passwd("--stdin", stdin=b"first\n")
        old = self.stored()
        for args, stdin, env in ((["--stdin"], b"\n", None),
                                 (["--stdin"], b"", None),
                                 ([], b"typed\n", None),          # not a terminal
                                 (["--stdin"], b"x\n", {"THIMSY_FAKE_FAIL": "cryptpw"}),
                                 (["--bogus"], b"", None),
                                 (["--stdin", "extra"], b"y\n", None)):
            with self.subTest(args=args, stdin=stdin, env=env):
                r = self.passwd(*args, stdin=stdin, env=env, check=False)
                self.assertIn(r.returncode, (1, 2))   # not 3, the published password's
                self.assertEqual(self.stored(), old)

    def test_a_password_ssh_would_refuse_is_not_stored(self) -> None:
        """dropbear refuses more than 100 bytes at every login (DROPBEAR_MAX_PASSWORD_LEN)."""
        self.passwd("--stdin", stdin=b"x" * 100 + b"\n")
        old = self.stored()
        self.assertEqual(old, sha512_crypt("x" * 100, "$6$FakeSalt") + "\n")
        for text in (b"x" * 101, "\u00e9".encode() * 51):   # bytes, not letters
            r = self.passwd("--stdin", stdin=text + b"\n", check=False)
            self.assertEqual(r.returncode, 1)
            self.assertIn(b"longer than", r.stderr)
            self.assertEqual(self.stored(), old)

    def test_a_release_image_never_takes_the_published_password(self) -> None:
        """CU-FIRST-IMAGE-8. No build.props counts as release."""
        self.passwd("--stdin", stdin=b"first\n")
        old = self.stored()
        for props in (None, "ro.thimsy.build.type=release\n"):
            if props:
                self.w.write("usr/share/thimsy/build.props", props)
            r = self.passwd("--stdin", stdin=b"thimsy\n", check=False)
            self.assertEqual(r.returncode, 3)   # the session names it to Nano (Debug.h kPublicStatus)
            self.assertIn(b"public", r.stderr)
            self.assertEqual(self.stored(), old)

    def test_a_dev_image_keeps_no_hash_of_the_published_password(self) -> None:
        """A dev image takes it, as its default: stored under a new salt, it was a password of the
        user's own to the release image the device is updated to, and SSH opened there with it."""
        for before in (None, b"first\n"):
            with self.subTest(before=before):
                self.w.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=dev\n")
                if before:
                    self.passwd("--stdin", stdin=before)
                r = self.passwd("--stdin", stdin=b"thimsy\n")
                self.assertIn(b"back to the default", r.stdout)
                self.assertFalse((self.w.root / HASH_REL).exists())
                # The update to a release image: no password, no key, so no SSH.
                self.w.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=release\n")
                self.w.write("storage/.config/thimsy/persist.props", "persist.thimsy.ssh.enabled=1\n")
                self.w.clear_calls()
                r = self.w.run(TestD50Ssh.D50, "start", check=False)
                self.assertEqual(r.returncode, 1)
                self.assertEqual([c for c in self.w.calls() if c["tool"] == "tcpsvd"], [])

    def test_running_ssh_takes_it_at_once(self) -> None:
        self.w.write("etc/shadow", IMAGE_SHADOW)
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n"
                     "tmpfs /etc/shadow tmpfs rw 0 0\n")
        self.passwd("--stdin", stdin=b"swordfish\n")
        self.assertEqual(self.w.read(SHADOW_REL).splitlines()[0],
                         "root:%s:19000:0:99999:7:::" % sha512_crypt("swordfish", "$6$FakeSalt"))
        self.w.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=dev\n")
        self.passwd("--default")
        self.assertEqual(self.w.read(SHADOW_REL).splitlines()[0],
                         "root:%s:19000:0:99999:7:::" % default_hash())

    def test_default_on_a_release_image(self) -> None:
        """CU-FIRST-IMAGE-8: there is no default there. The password is locked, with a key and
        without one."""
        self.w.write("etc/shadow", IMAGE_SHADOW)
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n"
                     "tmpfs /etc/shadow tmpfs rw 0 0\n")
        self.w.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=release\n")
        self.w.write(TestD50Ssh.KEYS_REL, "ssh-ed25519 AAAAC3Nz test\n")
        self.passwd("--stdin", stdin=b"swordfish\n")
        self.passwd("--default")
        self.assertEqual(self.w.read(SHADOW_REL).splitlines()[0], TestD50Ssh.LOCKED)
        (self.w.root / TestD50Ssh.KEYS_REL).unlink()
        self.passwd("--stdin", stdin=b"swordfish\n")
        self.w.write("dev/kmsg", "")
        self.passwd("--default")
        self.assertEqual(self.w.read(SHADOW_REL).splitlines()[0], TestD50Ssh.LOCKED)
        self.assertIn("nobody can log in until one is set", self.w.read("dev/kmsg"))

    def test_a_new_password_after_default_works_at_once(self) -> None:
        """Release image, no key, over SSH: --default, then a new password. The listener and the
        bound shadow stay, so the session's switches are still true and port 22 takes the new one."""
        self.w.write("etc/shadow", IMAGE_SHADOW)
        self.w.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=release\n")
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n"
                     "tmpfs /etc/shadow tmpfs rw 0 0\n")
        pidfile = self.w.root / "run/thimsy/ssh/tcpsvd.pid"
        self.passwd("--stdin", stdin=b"first\n")
        self.w.write("run/thimsy/ssh/tcpsvd.pid", "4242\n")   # the listener's; stop_pidfile removes it
        self.passwd("--default")
        self.assertEqual([c for c in self.w.calls() if c["tool"] == "umount"], [])
        self.assertTrue(pidfile.exists())
        self.passwd("--stdin", stdin=b"second\n")
        self.assertTrue(pidfile.exists())
        self.assertEqual(self.w.read(SHADOW_REL).splitlines()[0],
                         "root:%s:19000:0:99999:7:::" % sha512_crypt("second", "$6$FakeSalt"))

    def test_ssh_off_writes_no_shadow(self) -> None:
        self.passwd("--stdin", stdin=b"swordfish\n")
        self.assertFalse((self.w.root / SHADOW_REL).exists())


@needs_sh
class RcKMountsTest(WorldCase):
    def test_the_drives_and_an_unfinished_games_drive_are_unmounted(self) -> None:
        # CU-FIRST-BOOT-20: D60firstboot leaves the new drive on its seed folder when it stays in use.
        seed = "/run/thimsy/boot/firstboot.seed"
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\ntmpfs /run tmpfs rw 0 0\n"
                     "/dev/mmcblk1p4 /storage ext4 rw 0 0\n/dev/mmcblk1p6 %s exfat rw 0 0\n"
                     "/dev/sda1 /storage/1234-ABCD vfat rw 0 0\n" % seed)
        self.w.run("etc/init.d/rcK")
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "umount"],
                         [["/storage/1234-ABCD"], [seed], ["/storage"]])

    def test_roots_home_goes_before_the_data_partition(self) -> None:
        # CU-ARCD-24: S00base binds /root to a folder of /storage. While that mount was left, the file
        # system was never closed, and every start replayed its journal.
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\ntmpfs /run tmpfs rw 0 0\n"
                     "/dev/mmcblk1p4 /storage ext4 rw 0 0\n/dev/mmcblk1p4 /root ext4 rw 0 0\n"
                     "/dev/mmcblk1p6 /storage/1234-ABCD exfat rw 0 0\ntmpfs /tmp tmpfs rw 0 0\n")
        self.w.run("etc/init.d/rcK")
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "umount"],
                         [["/storage/1234-ABCD"], ["/root"], ["/storage"]])

    def test_the_ports_image_goes_before_its_drive(self) -> None:
        # CU-PORTS-IMAGE: mounted, and a new one that thimsy-session was filling when it was killed.
        fill = "/run/thimsy-ports/image"
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\ntmpfs /run tmpfs rw 0 0\n"
                     "/dev/mmcblk1p4 /storage ext4 rw 0 0\n/dev/mmcblk1p5 /storage/1234-ABCD exfat rw 0 0\n"
                     "/dev/loop0 /storage/ports ext4 rw 0 0\n/dev/loop1 %s ext4 rw 0 0\n" % fill)
        self.w.run("etc/init.d/rcK")
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "umount"],
                         [[fill], ["/storage/ports"], ["/storage/1234-ABCD"], ["/storage"]])


@needs_sh
class DevLogTest(WorldCase):
    """CU-FIRST-BOOT-17: the development images' S00devlog and first-start settings."""

    SCRIPT = LINUX / "board/common/rootfs-overlay-dev/etc/init.d/S00devlog"
    DEFAULTS = LINUX / "board/common/post-build.d/25-dev-defaults.sh"

    def setUp(self) -> None:
        super().setUp()
        self.w.write("etc/init.d/S00devlog", self.SCRIPT.read_text(encoding="utf-8"))
        os.chmod(str(self.w.root / "etc/init.d/S00devlog"), 0o755)
        self.w.write("run/thimsy/log/boot.log", "1.0 rcS: done\n")
        self.w.write("proc/cmdline", "init=/init loglevel=7\n")

    def once(self) -> None:
        self.w.run("etc/init.d/S00devlog", "once")

    def mounts(self, *more: str) -> None:
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n" + "".join(m + " rw 0 0\n" for m in more))

    def test_the_last_five_starts_are_kept(self) -> None:
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        for _ in range(7):
            self.once()
        log = self.w.root / "storage/.bootlog"
        self.assertEqual(sorted(p.name for p in log.iterdir()), ["3", "4", "5", "6", "7", "last"])
        self.assertIn("rcS: done", (log / "7/log/boot.log").read_text(encoding="utf-8"))
        self.assertIn("loglevel=7", (log / "7/state.txt").read_text(encoding="utf-8"))

    def test_starts_that_were_cut_short_do_not_stay_for_ever(self) -> None:
        # BOOT-1500: the clearing waits for the menu, so a start that ends before it removes nothing.
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        for n in ("1", "2", "3", "14", "15"):
            self.w.write("storage/.bootlog/%s/dmesg.txt" % n, "\n")
        self.w.write("storage/.bootlog/7x/kept", "\n")   # not a start's
        self.w.write("storage/.bootlog/last", "18\n")
        self.once()
        self.assertEqual(sorted(p.name for p in (self.w.root / "storage/.bootlog").iterdir()),
                         ["15", "19", "7x", "last"])

    def test_the_kernels_log_is_on_the_card_before_the_wait(self) -> None:
        # A start that resets while Nano loads: its dmesg is what one wants to see.
        script = self.SCRIPT.read_text(encoding="utf-8")
        body, _, tail = script.partition('\ncase ${1:-start} in\n')
        self.assertTrue(tail)
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.w.write("etc/init.d/devlog-test",
                     body + '\nmenu_wait() { ls "$OUT"; exit 0; }\nrun start\n')
        os.chmod(self.w.root / "etc/init.d/devlog-test", 0o755)
        self.assertEqual(self.w.run("etc/init.d/devlog-test").stdout.decode().split(), ["dmesg.txt"])
        self.assertIn(["/storage/.bootlog/1/dmesg.txt"],
                      [[a.replace(posix(self.w.root), "") for a in c["args"]] for c in self.w.calls() if c["tool"] == "fsync"])

    def recorded_start(self, tool: bool = True) -> List[str]:
        """S00devlog's record_start alone, with the menu on the screen; what thimsy-record-start was asked."""
        body, _, tail = self.SCRIPT.read_text(encoding="utf-8").partition('\ncase ${1:-start} in\n')
        self.assertTrue(tail)
        self.w.write("etc/init.d/devlog-test", body + "\nrecord_start\nwait\n")
        os.chmod(self.w.root / "etc/init.d/devlog-test", 0o755)
        write_lf(self.w.bin / "thimsy-record-start", '#!/bin/sh\nread -r on < "$THIMSY_ROOT/sys/kernel/tracing/tracing_on"\n'
                 'read -r around < "$THIMSY_ROOT/sys/kernel/debug/fault_around_bytes"\n'
                 'read -r fault < "$THIMSY_ROOT/sys/kernel/tracing/events/filemap/mm_filemap_fault/enable"\n'
                 'echo "$* $on $around $fault" >> "$THIMSY_ROOT/recorded"\n')
        os.chmod(str(self.w.bin / "thimsy-record-start"), 0o755)
        if not tool:
            (self.w.bin / "thimsy-record-start").unlink()
        self.w.write("run/thimsy/props/sys.thimsy.nano.menu_shown", "1")
        self.w.run("etc/init.d/devlog-test")
        recorded = self.w.root / "recorded"
        return recorded.read_text(encoding="utf-8").splitlines() if recorded.exists() else []

    def tracing(self) -> None:
        for name, was in (("sys/kernel/debug/fault_around_bytes", "65536"), ("sys/kernel/tracing/tracing_on", "1"),
                          ("sys/kernel/tracing/buffer_size_kb", "1408"), ("sys/kernel/tracing/events/enable", "0")):
            self.w.write(name, was + "\n")
        for event in ("add_to_page_cache", "get_pages", "fault"):
            for name, was in (("enable", "0"), ("filter", "none")):
                self.w.write("sys/kernel/tracing/events/filemap/mm_filemap_%s/%s" % (event, name), was + "\n")

    def test_a_start_is_recorded_once_when_asked(self) -> None:
        # CU-BOOT-1S-KERNEL-6
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.tracing()
        self.assertEqual(self.recorded_start(), [])       # not asked for: nothing is touched
        text = lambda name: (self.w.root / name).read_text(encoding="utf-8").strip()  # noqa: E731
        self.assertEqual(text("sys/kernel/tracing/buffer_size_kb"), "1408")
        self.w.write("storage/.record-start", "")
        self.assertEqual(self.recorded_start(), ["read 0 4096 1"])
        self.assertFalse((self.w.root / "storage/.record-start").exists())
        self.assertEqual(text("sys/kernel/tracing/events/filemap/mm_filemap_get_pages/filter"),
                         'comm != "thimsy-readahea"')
        # As it was, for the rest of this start.
        self.assertEqual(text("sys/kernel/debug/fault_around_bytes"), "65536")
        self.assertEqual(text("sys/kernel/tracing/events/enable"), "0")
        self.assertEqual(self.recorded_start(), ["read 0 4096 1"])    # and the next one is not

    def test_a_card_without_the_recording_tool_starts_as_ever(self) -> None:
        # CU-PROGRAMS-17: an order an earlier card left on /storage.
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.tracing()
        self.w.write("storage/.record-start", "")
        self.assertEqual(self.recorded_start(tool=False), [])
        self.assertFalse((self.w.root / "storage/.record-start").exists())
        self.assertEqual((self.w.root / "sys/kernel/debug/fault_around_bytes").read_text(encoding="utf-8").strip(), "65536")

    def test_a_kernel_that_cannot_record_starts_as_ever(self) -> None:
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.w.write("sys/kernel/debug/fault_around_bytes", "65536\n")
        self.w.write("storage/.record-start", "")
        self.assertEqual(self.recorded_start(), [])
        self.assertFalse((self.w.root / "storage/.record-start").exists())
        self.assertEqual((self.w.root / "sys/kernel/debug/fault_around_bytes").read_text(encoding="utf-8").strip(), "65536")

    def test_the_kernel_says_where_a_program_crashed(self) -> None:
        # CU-ARCD-7: also with no data partition, for the serial console and a shell.
        for storage in ("/dev/mmcblk1p4 /storage ext4", "tmpfs /storage tmpfs"):
            self.mounts(storage)
            self.w.write("proc/sys/debug/exception-trace", "0\n")
            self.once()
            self.assertEqual(self.w.read("proc/sys/debug/exception-trace"), "1\n", storage)
        self.assertIn("CONFIG_SYSCTL_EXCEPTION_TRACE=y\n",
                      (LINUX / "gpl/generated/rk3566/linux/config").read_text(encoding="utf-8"))

    def test_a_crash_of_nano_is_kept_whole_and_in_no_copy(self) -> None:
        # CU-NANO-HEAP: the file thimsy-session allows Nano (core/Accounts.h), in a folder of nano's.
        accounts = (LINUX / "src/thimsy-session/src/core/Accounts.h").read_text(encoding="utf-8")
        core = re.search(r'kNanoCorePattern = "([^"]+)"', accounts).group(1)
        self.assertIn("%E", core)   # by program: a helper Nano starts inherits the limit
        self.w.write("proc/sys/kernel/core_pattern", "core\n")
        self.mounts("tmpfs /storage tmpfs")
        self.once()
        self.assertEqual(self.w.read("proc/sys/kernel/core_pattern"), "core\n")   # never into RAM
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        (self.w.root / "run/thimsy/info").mkdir(parents=True)
        self.w.write(core.lstrip("/"), "a password\n")
        self.once()
        self.assertEqual(self.w.read("proc/sys/kernel/core_pattern"), core + "\n")
        folder = self.w.root / os.path.dirname(core).lstrip("/")
        self.assertEqual(folder.stat().st_mode & 0o777, 0o700)
        self.assertIn(["1000:1000", os.path.dirname(core)],
                      [c["args"] for c in self.w.calls() if c["tool"] == "chown"])
        with tarfile.open(self.w.root / "run/thimsy/info/thimsy-boot-log.tar.gz") as copy:
            self.assertEqual([n for n in copy.getnames() if "core" in n], [])
        self.assertIn("CONFIG_COREDUMP=y\n",
                      (LINUX / "gpl/generated/rk3566/linux/config").read_text(encoding="utf-8"))

    def test_the_new_games_drive_is_not_copied(self) -> None:
        # CU-FIRST-BOOT-20: D60firstboot has it mounted on a folder in boot/ while it fills it.
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.w.write("run/thimsy/boot/setup.log", "Copying the pack-in games.\n")
        self.w.write("run/thimsy/boot/firstboot.seed/ROMs/nes/New.nes", "NEW")
        self.once()
        boot = self.w.root / "storage/.bootlog/1/boot"
        self.assertEqual([p.name for p in boot.iterdir()], ["setup.log"])

    CLOCK = "counter=48000000\nfrequency=24000000\nboottime_ns=1500000000\n"

    def boot_clock(self, body: str) -> None:
        write_lf(self.w.bin / "boot-clock", "#!/bin/sh\n" + body)
        os.chmod(str(self.w.bin / "boot-clock"), 0o755)

    def test_the_loaders_times_are_kept(self) -> None:
        # tools/boot_times.py: U-Boot's stages from the device tree, and one reading of both clocks.
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.w.write("proc/device-tree/bootstage/3/name", "board_init_f\0")
        self.w.write("proc/device-tree/bootstage/3/mark", "\0\0\x01\x02")
        self.boot_clock("printf 'counter=48000000\\nfrequency=24000000\\nboottime_ns=1500000000\\n'\n")
        self.once()
        out = self.w.root / "storage/.bootlog/1"
        self.assertEqual((out / "bootstage/3/mark").read_bytes(), b"\0\0\x01\x02")
        self.assertEqual((out / "bootstage/3/name").read_bytes(), b"board_init_f\0")
        self.assertEqual((out / "boot/clock").read_text(encoding="utf-8"), self.CLOCK)

    def test_a_clock_reading_already_made_is_kept(self) -> None:
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.w.write("run/thimsy/boot/clock", self.CLOCK)
        self.boot_clock("echo other\n")
        self.once()
        self.assertEqual(self.w.read("storage/.bootlog/1/boot/clock"), self.CLOCK)

    def test_a_loader_without_times_leaves_nothing(self) -> None:
        # An older U-Boot, and a machine without the ARM counter.
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.boot_clock("echo 'boot-clock: no ARM counter on this machine' >&2\nexit 1\n")
        self.once()
        out = self.w.root / "storage/.bootlog/1"
        self.assertTrue((out / "state.txt").is_file())
        self.assertFalse((out / "bootstage").exists())
        self.assertFalse((out / "boot/clock").exists())

    def test_nothing_is_written_to_a_tmpfs(self) -> None:
        self.mounts("tmpfs /storage tmpfs")
        self.once()
        self.assertFalse((self.w.root / "storage/.bootlog").exists())
        self.assertIn("not kept", self.w.read("dev/kmsg"))

    def test_windows_gets_a_copy(self) -> None:
        # The info drive (mounted again read-only afterwards), then the games drive once it is there.
        (self.w.root / "run/thimsy/info").mkdir(parents=True)
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.once()
        self.assertTrue((self.w.root / "run/thimsy/info/thimsy-boot-log.tar.gz").is_file())
        self.assertEqual([c["args"][1] for c in self.w.calls() if c["tool"] == "mount"][-2:],
                         ["remount,rw", "remount,ro"])
        (self.w.root / "storage/1234-ABCD").mkdir()
        self.mounts("/dev/mmcblk1p4 /storage ext4", "/dev/mmcblk1p6 /storage/1234-ABCD exfat")
        self.w.clear_calls()
        self.once()
        self.assertTrue((self.w.root / "storage/1234-ABCD/thimsy-boot-log.tar.gz").is_file())
        self.assertEqual([c for c in self.w.calls() if c["tool"] == "mount" and "debugfs" not in c["args"]], [])

    def test_the_emmc_is_write_protected_and_the_card_is_not(self) -> None:
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        for disk, kind in (("mmcblk0", "MMC"), ("mmcblk1", "SD")):
            self.w.write("sys/class/block/%s/device/type" % disk, kind + "\n")
            self.w.write("sys/class/block/%s/force_ro" % disk, "0\n")
        self.once()
        self.assertEqual(self.w.read("sys/class/block/mmcblk0/force_ro"), "1\n")
        self.assertEqual(self.w.read("sys/class/block/mmcblk1/force_ro"), "0\n")

    def test_a_sleep_that_did_not_come_back_is_said_at_the_next_start(self) -> None:
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        marks = "40.900 suspend: mem, mem_sleep [s2idle] deep\n"
        self.w.write("storage/.bootlog/sleep.txt", marks)
        self.once()
        self.assertEqual(self.w.read("storage/.bootlog/1/last-sleep.txt"), marks)
        self.assertFalse((self.w.root / "storage/.bootlog/sleep.txt").exists())
        self.assertIn("did not come back from its sleep; it stopped at: 40.900 suspend: mem", self.w.read("dev/kmsg"))

    def test_the_sleep_tests_steps_go_with_the_next_starts_logs(self) -> None:
        # thimsy-sleep-test's file stays where it is: its "report" reads it after the restart.
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.w.write("storage/.bootlog/sleep-test.txt", "9.1 begin devices 2/3\n")
        self.once()
        for p in ("storage/.bootlog/1/last-sleep-test.txt", "storage/.bootlog/sleep-test.txt"):
            self.assertEqual(self.w.read(p), "9.1 begin devices 2/3\n", p)

    def test_a_line_cut_short_by_the_power_still_counts(self) -> None:
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.w.write("storage/.bootlog/sleep.txt", "41.1 screen: backlight at 128\n90.2 suspend: me")
        self.once()
        self.assertIn("it stopped at: 90.2 suspend: me", self.w.read("dev/kmsg"))

    def test_a_sleep_that_came_back_is_kept_without_a_warning(self) -> None:
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.w.write("storage/.bootlog/sleep.txt", "40.9 suspend: mem, mem_sleep [s2idle] deep\n"
                     "41.0 resumed after 9.0 s: woken by irq 35 (rk817)\n41.1 screen: backlight at 128\n")
        self.once()
        self.assertIn("screen: backlight", self.w.read("storage/.bootlog/1/last-sleep.txt"))
        self.assertNotIn("did not come back", self.w.read("dev/kmsg"))

    def test_the_open_sound_device_and_the_mixer_are_kept(self) -> None:
        # The RG ARC-D's silent first start: nothing on the card said whether a stream was open.
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        pcm = "proc/asound/card1/pcm0p/sub0/"
        self.w.write("proc/uptime", "41.25 100.00\n")
        self.w.write("proc/asound/card0/pcm0p/sub0/hw_params", "closed\n")
        self.w.write(pcm + "hw_params", "access: MMAP_INTERLEAVED\nformat: S16_LE\nrate: 48000 (48000/1)\n")
        self.w.write(pcm + "status", "state: RUNNING\nhw_ptr      : 9600\n")
        # The codec's widgets (sysfs); the card's ends and the amplifier (debugfs).
        self.w.write("sys/devices/platform/sound/fe410000.i2s-rk817-hifi/dapm_widget", "DAC L: On\n")
        debug = "sys/kernel/debug/"
        self.w.write(debug + "asoc/rk817_ext/dapm/Internal Speakers", "Internal Speakers: On  in 1 out 1\n more\n")
        self.w.write(debug + "asoc/rk817_ext/audio-amplifier/dapm/Speaker Amp DRV", "Speaker Amp DRV: Off  in 0 out 1\n")
        self.w.write(debug + "gpio", " gpio-146 (                    |enable              ) out hi\n"
                     " gpio-7   (                    |other               ) out lo\n")
        self.w.write("run/thimsy/props/sys.thimsy.audio.card", "1")
        self.once()
        sound = self.w.read("storage/.bootlog/1/sound.txt")
        for want in ("== 41.25\n", "-- /proc/asound/card0/pcm0p/sub0/hw_params\nclosed\n",
                     "-- /proc/asound/card1/pcm0p/sub0/hw_params\naccess: MMAP_INTERLEAVED\n",
                     "hw_ptr      : 9600\n", "-- amixer -c 1\n", "DAC L: On\n",
                     "Internal Speakers: On  in 1 out 1\n",
                     "Speaker Amp DRV: Off  in 0 out 1\n", "|enable              ) out hi\n",
                     "sys.thimsy.audio.card=1\n"):
            self.assertIn(want, sound)
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "amixer"],
                         [["-c", "0"], ["-c", "1"]])
        self.assertNotIn("|other", sound)
        self.assertNotIn("debugfs", [a for c in self.w.calls() if c["tool"] == "mount" for a in c["args"]])

    def test_debugfs_is_mounted_for_the_look_only(self) -> None:
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.w.write("proc/uptime", "41.25 100.00\n")
        self.w.write("proc/asound/card1/pcm0p/sub0/hw_params", "closed\n")
        self.once()
        calls = [(c["tool"], c["args"]) for c in self.w.calls() if c["tool"] in ("mount", "umount")]
        at = [i for i, (tool, args) in enumerate(calls) if tool == "mount" and "debugfs" in args]
        self.assertEqual(len(at), 1, calls)
        self.assertEqual(calls[at[0] + 1][0], "umount", calls)
        self.assertTrue(calls[at[0] + 1][1][-1].endswith("/sys/kernel/debug"), calls)

    def test_sound_is_written_when_it_changes_and_no_more(self) -> None:
        # sound_log as run() calls it, once a pass: an entry, the positions once more, silence, an
        # entry for a game that opens the device.
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        pcm = "proc/asound/card1/pcm0p/sub0/"
        self.w.write("proc/uptime", "41.25 100.00\n")
        self.w.write(pcm + "hw_params", "closed\n")
        script = (LINUX / "board/common/rootfs-overlay-dev/etc/init.d/S00devlog").read_text(encoding="utf-8")
        body, _, tail = script.partition('\ncase ${1:-start} in\n')
        self.assertTrue(tail)
        self.w.write("etc/init.d/devlog-test", body + '\nOUT=$R/out\nmkdir -p "$OUT"\n'
                     "sound_log; sound_log; sound_log; sound_log\n"
                     'printf "rate: 48000\\n" > "$R/%shw_params"\n'
                     'printf "state: RUNNING\\nhw_ptr      : 512\\n" > "$R/%sstatus"\n'
                     "sound_log; sound_log; sound_log\n" % (pcm, pcm))
        os.chmod(self.w.root / "etc/init.d/devlog-test", 0o755)
        self.w.run("etc/init.d/devlog-test")
        sound = self.w.read("out/sound.txt")
        self.assertEqual((sound.count("== 41.25"), sound.count("-- the same, at the next look")), (2, 2), sound)
        self.assertEqual(sound.count("hw_ptr      : 512"), 2, sound)
        self.assertEqual(sum(1 for c in self.w.calls() if c["tool"] == "amixer"), 2)

    def test_the_copies_wait_for_the_menu_but_not_for_ever(self) -> None:
        # BOOT-1500: no log copy while Nano loads; a start with a dark screen still leaves its logs.
        script = self.SCRIPT.read_text(encoding="utf-8")
        body, _, tail = script.partition('\ncase ${1:-start} in\n')
        self.assertTrue(tail)
        self.w.write("etc/init.d/devlog-test", body + "\nMENU_WAIT_S=1\nmenu_wait\necho $i\n")
        os.chmod(self.w.root / "etc/init.d/devlog-test", 0o755)
        shown = "run/thimsy/props/sys.thimsy.nano.menu_shown"
        for text, looks in ((None, "5"), ("0", "5"), ("1", "0")):   # the store writes no newline
            if text is not None:
                self.w.write(shown, text)
            with self.subTest(menu_shown=text):
                self.assertEqual(self.w.run("etc/init.d/devlog-test").stdout.decode().strip(), looks)
        run = body.partition("\nrun() {")[2]
        for later in ("crash_records", "loader_times", "copy_logs\n\t\tfor_windows"):
            self.assertLess(run.index("menu_wait\n"), run.index(later), later)
        self.assertLess(run.index("protect_emmc\n\t["), run.index("menu_wait\n"))   # at once, as before

    def test_a_crash_record_is_kept_once(self) -> None:
        self.mounts("/dev/mmcblk1p4 /storage ext4")
        self.w.write("sys/fs/pstore/dmesg-ramoops-0", "Kernel panic\n")
        self.once()
        self.assertEqual(self.w.read("storage/.bootlog/1/crash/dmesg-ramoops-0"), "Kernel panic\n")
        self.assertFalse((self.w.root / "sys/fs/pstore/dmesg-ramoops-0").exists())

    def test_the_defaults_are_only_development_images(self) -> None:
        props = "usr/share/thimsy/persist-defaults.props"
        theme = "persist.gammaos.nano.nav_sounds=0\n"
        for kind, want in (("release", theme),
                           ("dev", theme + "persist.thimsy.usb.debug=1\n")):
            self.w.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=%s\n" % kind)
            # A target an earlier build had left: its Never goes.
            self.w.write(props, theme + ("persist.thimsy.system.screen_off_timeout=-1\n" if kind == "dev" else ""))
            for _ in range(2):   # the target is built again and again
                assert SH is not None
                subprocess.run(SH + [posix(self.DEFAULTS), posix(self.w.root)], check=True)
            self.assertEqual(self.w.read(props), want, kind)

    def test_an_idle_home_sleeps_after_a_minute_as_on_android(self) -> None:
        # CU-ARCD-SLEEP-11: no image's defaults name a Screen Timeout, so Nano's own holds: 60000 ms, in
        # the timer and in the row that shows it, in the code both builds share.
        key = "persist.thimsy.system.screen_off_timeout"
        named = [p for d in ("board", "package", "configs") for p in (LINUX / d).rglob("*")
                 if p.is_file() and p.suffix in (".props", ".sh", ".json", ".mk", ".in", "")
                 and re.search(rb"(?m)^\s*(echo \"?)?" + key.encode() + rb"=", p.read_bytes())]
        self.assertEqual(named, [])
        nano = LINUX.parent / "nano"
        self.assertIn('readSettingValue(SettingSource::kSystem, "screen_off_timeout", "60000")',
                      (nano / "NanoMenuInput.cpp").read_text(encoding="utf-8"))
        for name in ("NanoMenuSettingsTree.cpp", "NanoMenuPS3Menu.cpp"):
            self.assertRegex((nano / name).read_text(encoding="utf-8"), r'"screen_off_timeout", "60000"', name)


@needs_sh
class TestD20Sound(WorldCase):
    """D20sound waits for device.json's audio.card_index (ro.thimsy.device.audio.card_index), the
    card the session's ALSA_CARD and /etc/alsa/conf.d/10-thimsy-default.conf use, and warns when
    device.json's audio.card is not that card or sits at another index (the ARCs: card 1 behind
    HDMI's card 0, a Phase 0 check)."""

    D20 = INITD + "/deferred/D20sound"

    def setUp(self) -> None:
        super().setUp()
        for d in ("run/thimsy/props/ro", "run/thimsy/log", "storage/.config/thimsy"):
            (self.w.root / d).mkdir(parents=True, exist_ok=True)
        conf = self.w.read("etc/thimsy/init.conf")
        self.w.write("etc/thimsy/init.conf", conf + "THIMSY_SOUND_WAIT_S=1\n")

    def device(self, index: Optional[str], name: Optional[str]) -> None:
        for key, v in (("card_index", index), ("card", name)):
            rel = "run/thimsy/props/ro/ro.thimsy.device.audio." + key
            if v is None:
                p = self.w.root / rel
                if p.exists():
                    p.unlink()
            else:
                self.w.write(rel, v + "\n")

    def cards(self, *ids: str) -> None:
        for n, i in enumerate(ids):
            self.w.write("proc/asound/card%d/id" % n, i + "\n")

    def alsactl(self) -> List[List[str]]:
        return [c["args"] for c in self.w.calls() if c["tool"] == "alsactl"]

    def kmsg(self) -> str:
        return self.w.read("dev/kmsg")

    def test_the_arcs_card_one_behind_hdmi(self) -> None:
        self.device("1", "rk817_ext")
        self.cards("hdmisound", "rk817ext")
        self.w.write("storage/.config/thimsy/root/asound.state", "state\n")
        self.w.run(self.D20, "start")
        self.assertEqual(self.alsactl(), [["-f", "/storage/.config/thimsy/root/asound.state", "restore"]])
        self.assertEqual(self.kmsg(), "")
        self.w.clear_calls()
        self.w.run(self.D20, "stop")
        self.assertEqual(self.alsactl(), [["-f", "/storage/.config/thimsy/root/asound.state", "store"]])

    def test_no_card_index_is_card_zero(self) -> None:
        self.device(None, None)
        self.cards("rk817ext")
        self.w.write("storage/.config/thimsy/root/asound.state", "state\n")
        self.w.run(self.D20, "start")
        self.assertEqual(len(self.alsactl()), 1)
        self.assertEqual(self.kmsg(), "")

    def test_a_wrong_index_is_reported(self) -> None:
        # device.json says card 1, but the kernel made the codec card 0 (no HDMI card first).
        self.device("1", "rk817_ext")
        self.cards("rk817ext")
        self.w.run(self.D20, "start")
        self.assertEqual(self.alsactl(), [])
        self.assertIn("no sound card (card1)", self.w.boot_log())
        self.assertIn("rk817_ext is card0: device.json's audio.card_index 1 is wrong", self.kmsg())
        self.w.clear_calls()
        self.w.run(self.D20, "stop")
        self.assertEqual(self.alsactl(), [])

    def test_another_card_at_the_index_is_reported(self) -> None:
        self.device("0", "rk817_ext")
        self.cards("hdmisound", "rk817ext")
        self.w.run(self.D20, "start")
        self.assertIn("card0 is 'hdmisound', not device.json's audio.card rk817_ext", self.kmsg())
        self.assertIn("rk817_ext is card1: device.json's audio.card_index 0 is wrong", self.kmsg())

    def test_first_boot_sets_the_codecs_output_and_level(self) -> None:
        # CU-FIRST-BOOT-18: mainline's control names, on device.json's card, on the loudness scale.
        self.device("1", "rk817_ext")
        self.cards("hdmisound", "rk817ext")
        self.w.write("run/thimsy/family", "rk3566\n")
        self.w.run(self.D20, "start")
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "amixer"],
                         [["-q", "-c", "1", "cset", "name=Playback Mux", "HP"],
                          ["-q", "-M", "-c", "1", "sset", "Master", "playback", "60%"]])
        self.assertEqual(self.kmsg(), "")

    # Multi-Volume on (the session's "own"): the volume at power-off may be another output's, so the
    # card's is restored at its lowest, every other control as it was, and the session is told.
    STATE = (
        "state.rk817ext {\n"
        "\tcontrol.1 {\n\t\tiface MIXER\n\t\tname 'Master Playback Volume'\n\t\tvalue.0 %(l)s\n"
        "\t\tvalue.1 %(l)s\n\t\tcomment {\n\t\t\taccess 'read write'\n\t\t\ttype INTEGER\n"
        "\t\t\tcount 2\n\t\t\trange '0 - 255'\n\t\t\tdbmin -9500\n\t\t\tdbvalue.0 -700\n\t\t}\n\t}\n"
        "\tcontrol.2 {\n\t\tiface MIXER\n\t\tname 'Master Capture Volume'\n\t\tvalue.0 255\n"
        "\t\tvalue.1 255\n\t}\n"
        "\tcontrol.3 {\n\t\tiface MIXER\n\t\tname 'Playback Mux'\n\t\tvalue HP\n\t}\n}\n")

    def props_set(self) -> List[List[str]]:
        return [c["args"] for c in self.w.calls() if c["tool"] == "thimsy-prop"]

    def test_a_level_per_output_is_restored_at_its_lowest(self) -> None:
        self.device("1", "rk817_ext")
        self.cards("hdmisound", "rk817ext")
        (self.w.root / "run/thimsy/boot").mkdir(parents=True, exist_ok=True)
        self.w.write("run/thimsy/props/sys.thimsy.audio.restore", "own")
        self.w.write("storage/.config/thimsy/root/asound.state", self.STATE % {"l": "236"})
        self.w.run(self.D20, "start")
        self.assertEqual(self.alsactl(), [["-f", "/run/thimsy/boot/asound.lowest", "restore"]])
        restored = [ln.strip() for ln in self.w.read("run/thimsy/boot/asound.lowest").splitlines()]
        self.assertEqual(restored, [ln.strip() for ln in (self.STATE % {"l": "0"}).splitlines()])
        self.assertEqual(self.w.read("storage/.config/thimsy/root/asound.state"), self.STATE % {"l": "236"})
        self.assertEqual(self.props_set(), [["set", "sys.thimsy.audio.restore", "lowest"]])
        self.assertEqual(self.kmsg(), "")

    def test_a_level_per_output_with_no_saved_state(self) -> None:
        self.device("1", "rk817_ext")
        self.cards("hdmisound", "rk817ext")
        self.w.write("run/thimsy/family", "rk3566\n")
        self.w.write("run/thimsy/props/sys.thimsy.audio.restore", "own")
        self.w.run(self.D20, "start")
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "amixer"][1],
                         ["-q", "-M", "-c", "1", "sset", "Master", "playback", "0%"])
        self.assertEqual(self.props_set(), [["set", "sys.thimsy.audio.restore", "lowest"]])

    def test_one_level_is_restored_as_it_was(self) -> None:
        # Multi-Volume off (no key), and the session has set the level already (an empty one).
        self.device("1", "rk817_ext")
        self.cards("hdmisound", "rk817ext")
        self.w.write("storage/.config/thimsy/root/asound.state", self.STATE % {"l": "236"})
        for key in (None, ""):
            with self.subTest(key=key):
                self.w.clear_calls()
                if key is not None:
                    self.w.write("run/thimsy/props/sys.thimsy.audio.restore", key)
                self.w.run(self.D20, "start")
                self.assertEqual(self.alsactl(), [["-f", "/storage/.config/thimsy/root/asound.state", "restore"]])
                self.assertEqual(self.props_set(), [])

    def test_a_bad_index_falls_back_to_card_zero(self) -> None:
        self.device("one", None)
        self.cards("rk817ext")
        self.w.write("storage/.config/thimsy/root/asound.state", "state\n")
        self.w.run(self.D20, "start")
        self.assertEqual(len(self.alsactl()), 1)
        self.assertIn("audio.card_index 'one' is not a card number", self.w.boot_log())


    # CU-REVIEW-48: the state is in root/, root's folder in the config folder, because
    # alsactl store writes STATE.new beside it following links (the fake alsactl does too):
    # a link planted at asound.state.new in the config folder is never written through. A
    # state an earlier image left in the config folder is not adopted (a hard link nano
    # planted to persist.lock would pass thimsy_own_file); it is left unused and the state is
    # made again in root/. A link in root/ is not restored from, and the store makes root's
    # own file first. An empty file is no state.
    @needs_links
    def test_a_planted_state_link_is_not_followed(self) -> None:
        self.device("0", None)
        self.cards("rk817ext")
        cfg = self.w.root / "storage/.config/thimsy"
        state = cfg / "root/asound.state"
        (cfg / "root").mkdir()
        write_lf(state, "")
        self.w.run(self.D20, "start")
        self.assertEqual(self.alsactl(), [])          # empty: no state yet
        victim = self.w.root / "victim"
        write_lf(victim, "victim\n")
        state.unlink()
        os.symlink(str(victim), str(state))
        os.symlink(str(victim), str(cfg / "asound.state.new"))
        self.w.clear_calls()
        self.w.run(self.D20, "start")
        self.assertEqual(self.alsactl(), [])          # not restored through the link
        self.assertIn("asound.state is not root's own file", self.kmsg())
        self.w.run(self.D20, "stop")
        self.assertEqual(self.alsactl(),
                         [["-f", "/storage/.config/thimsy/root/asound.state", "store"]])
        self.assertTrue(state.is_file() and not state.is_symlink())
        self.assertEqual(state.stat().st_mode & 0o777, 0o600)
        self.assertEqual(state.read_text(encoding="utf-8"), "stored\n")
        self.assertFalse(os.path.lexists(str(cfg / "root/asound.state.new")))
        # Neither the link that was the state nor the one at the config folder's .new name
        # was written through.
        self.assertEqual(victim.read_text(encoding="utf-8"), "victim\n")
        self.assertTrue(os.path.islink(str(cfg / "asound.state.new")))
        # A state in the config folder itself is not adopted, however
        # root's it looks: a hard link nano planted to a root:nano file
        # there passes thimsy_own_file. The defaults are used, the old
        # name is left where it is (S00base's old_names removes it before
        # Nano at the next boot), and no state appears in root/.
        state.unlink()
        write_lf(cfg / "persist.lock", "state\n")
        os.link(str(cfg / "persist.lock"), str(cfg / "asound.state"))
        self.w.clear_calls()
        self.w.run(self.D20, "start")
        self.assertEqual(self.alsactl(), [])          # not restored from the old place
        self.assertEqual((cfg / "asound.state").read_text(encoding="utf-8"), "state\n")
        self.assertEqual((cfg / "persist.lock").stat().st_nlink, 2)
        self.assertFalse(state.exists())

    # A root/ that is not root's own folder (only when S00base's config_names could not make
    # it) is not read through: the defaults are used, with the warning, and the state behind
    # the link is not restored from.
    @needs_links
    def test_a_root_folder_that_is_a_link_is_not_read(self) -> None:
        self.device("0", None)
        self.cards("rk817ext")
        cfg = self.w.root / "storage/.config/thimsy"
        elsewhere = self.w.root / "elsewhere"
        elsewhere.mkdir()
        write_lf(elsewhere / "asound.state", "state\n")
        os.symlink(str(elsewhere), str(cfg / "root"))
        self.w.run(self.D20, "start")
        self.assertEqual(self.alsactl(), [])
        self.assertIn("/storage/.config/thimsy/root is not root's own folder: the sound defaults "
                      "are used", self.kmsg())
        self.assertNotIn("asound.state is not root's own file", self.kmsg())
        self.assertEqual((elsewhere / "asound.state").read_text(encoding="utf-8"), "state\n")


@needs_sh
class TestD35Bluetooth(WorldCase):
    """D35bluetooth: D-Bus, then bluetoothd, only when device.json says "bluetooth": true and the
    user turned Bluetooth on (persist.thimsy.bluetooth.enabled=1); stop ends bluetoothd, then
    the bus."""

    D35 = INITD + "/deferred/D35bluetooth"
    DAEMONS = ("dbus-daemon", "dbus-uuidgen", "bluetoothd")

    def setUp(self) -> None:
        super().setUp()
        for d in ("run/thimsy/props/ro", "run/thimsy/log", "storage/.config/thimsy"):
            (self.w.root / d).mkdir(parents=True, exist_ok=True)
        conf = self.w.read("etc/thimsy/init.conf")
        self.w.write("etc/thimsy/init.conf", conf + "THIMSY_BT_WAIT_S=1\n")

    def device(self, has_bt: Optional[str], enabled: Optional[str], controller: bool = True,
               kernel: bool = True) -> None:
        if has_bt is not None:
            self.w.write("run/thimsy/props/ro/ro.thimsy.device.bluetooth", has_bt + "\n")
        if enabled is not None:
            self.w.write("storage/.config/thimsy/persist.props",
                         "persist.thimsy.bluetooth.enabled=%s\n" % enabled)
        if kernel:
            (self.w.root / "sys/class/bluetooth").mkdir(parents=True, exist_ok=True)
        if controller:
            (self.w.root / "sys/class/bluetooth/hci0").mkdir(parents=True, exist_ok=True)

    def daemon_calls(self):
        return [(c["tool"], c["args"]) for c in self.w.calls() if c["tool"] in self.DAEMONS]

    def test_started_only_with_the_hardware_and_the_switch(self) -> None:
        # 3: this device has no Bluetooth (Nano turns its switch back off).
        for has_bt, enabled, code in (("true", None, 0), ("true", "0", 0), (None, "1", 3),
                                      ("false", "1", 3)):
            with self.subTest(has_bt=has_bt, enabled=enabled):
                self.tearDown()
                self.setUp()
                self.device(has_bt, enabled)
                r = self.w.run(self.D35, "start", check=False)
                self.assertEqual(r.returncode, code)
                self.assertEqual(self.daemon_calls(), [])
                self.assertFalse((self.w.root / "run/dbus-daemon.pid").exists())

    def test_on_starts_the_bus_then_bluetoothd(self) -> None:
        self.device("true", "1")
        self.w.run(self.D35, "start")
        # Both daemons are background jobs: their fakes may log after the script has returned.
        end = time.monotonic() + 10
        while len(self.daemon_calls()) < 3 and time.monotonic() < end:
            time.sleep(0.05)
        self.assertEqual(self.daemon_calls(),
                         [("dbus-uuidgen", ["--ensure"]),
                          ("dbus-daemon", ["--system", "--nofork", "--nopidfile"]),
                          ("bluetoothd", ["-n"])])
        for pid in ("run/dbus-daemon.pid", "run/bluetoothd.pid"):
            self.assertTrue(self.w.read(pid).strip().isdigit(), pid)
        self.assertTrue((self.w.root / "storage/.config/thimsy/bluetooth").is_dir())
        self.assertIn("D-Bus and bluetoothd started", self.w.boot_log())
        self.w.run(self.D35, "stop")
        for pid in ("run/dbus-daemon.pid", "run/bluetoothd.pid"):
            self.assertFalse((self.w.root / pid).exists(), pid)

    def test_no_controller(self) -> None:
        self.device("true", "1", controller=False)
        t0 = time.monotonic()
        r = self.w.run(self.D35, "start", check=False)
        self.assertGreaterEqual(time.monotonic() - t0, 0.9)  # THIMSY_BT_WAIT_S=1
        self.assertEqual(r.returncode, 3)
        self.assertEqual(self.daemon_calls(), [])
        self.assertIn("there is no controller", self.w.boot_log())

    def test_no_bluetooth_in_the_kernel_does_not_wait(self) -> None:
        conf = self.w.read("etc/thimsy/init.conf")
        self.w.write("etc/thimsy/init.conf", conf + "THIMSY_BT_WAIT_S=30\n")
        self.device("true", "1", controller=False, kernel=False)
        t0 = time.monotonic()
        r = self.w.run(self.D35, "start", check=False)
        self.assertLess(time.monotonic() - t0, 15)
        self.assertEqual(r.returncode, 3)
        self.assertEqual(self.daemon_calls(), [])
        self.assertIn("the kernel has no Bluetooth", self.w.boot_log())

    def test_no_bus_no_bluetoothd(self) -> None:
        self.device("true", "1")
        r = self.w.run(self.D35, "start", check=False, env={"THIMSY_FAKE_FAIL": "dbus"})
        self.assertEqual(r.returncode, 1)
        self.assertNotIn("bluetoothd", [t for t, _ in self.daemon_calls()])
        self.assertIn("the D-Bus system bus did not start", self.w.read("dev/kmsg"))
        self.assertFalse((self.w.root / "run/dbus-daemon.pid").exists())

    def running(self) -> List[str]:
        """The daemons in the fake /proc."""
        return sorted(p.read_text(encoding="utf-8").strip()
                      for p in (self.w.root / "proc").glob("[0-9]*/comm"))

    def test_a_bluetoothd_that_ends_at_once_is_a_failed_start(self) -> None:
        # Nano then knows that On did nothing, and On again tries again: nothing is left running,
        # and what bluetoothd said is kept.
        self.device("true", "1")
        r = self.w.run(self.D35, "start", check=False, env={"THIMSY_FAKE_FAIL": "bluetoothd"})
        self.assertEqual(r.returncode, 1)
        self.assertIn("bluetoothd ended at its start (see /run/thimsy/log/bluetoothd.log)",
                      self.w.read("dev/kmsg"))
        self.assertNotIn("D-Bus and bluetoothd started", self.w.boot_log())
        self.assertIn("the fake bluetoothd cannot work", self.w.read("run/thimsy/log/bluetoothd.log"))
        self.assertEqual(self.running(), [])
        self.assertEqual(sorted(p.name for p in (self.w.root / "run").glob("*.pid")), [])
        self.w.run(self.D35, "start")
        self.assertEqual(self.running(), ["bluetoothd", "dbus-daemon"])
        self.w.run(self.D35, "stop")
        self.assertEqual(self.running(), [])

    def test_a_second_start_leaves_the_running_daemons_alone(self) -> None:
        # rcD's start and Nano's switch at the same boot.
        self.device("true", "1")
        self.w.run(self.D35, "start")
        pids = [self.w.read(p) for p in ("run/dbus-daemon.pid", "run/bluetoothd.pid")]
        self.w.run(self.D35, "start")
        self.assertEqual([t for t, _ in self.daemon_calls()], ["dbus-uuidgen", "dbus-daemon", "bluetoothd"])
        self.assertEqual([self.w.read(p) for p in ("run/dbus-daemon.pid", "run/bluetoothd.pid")], pids)
        self.w.run(self.D35, "stop")

    def test_a_daemon_that_ended_and_is_not_collected_does_not_run(self) -> None:
        # A zombie keeps its pid and its name; only its state says so.
        ended = subprocess.Popen(SH + ["-c", "echo $$; exec sleep 60"], stdout=subprocess.PIPE)
        try:
            pid = ended.stdout.readline().decode().strip()   # the shell's own number for it
            self.device("true", "1")
            self.w.write("run/bluetoothd.pid", pid + "\n")
            self.w.write("proc/%s/comm" % pid, "bluetoothd\n")
            self.w.write("proc/%s/stat" % pid, "%s (bluetoothd) Z 1 1 1 0 -1\n" % pid)
            self.w.run(self.D35, "start")
            self.assertIn("bluetoothd", [t for t, _ in self.daemon_calls()])
            self.assertNotEqual(self.w.read("run/bluetoothd.pid").strip(), pid)
            self.w.run(self.D35, "stop")
        finally:
            ended.kill()
            ended.wait()
            ended.stdout.close()

    def test_stop_without_a_start(self) -> None:
        self.w.run(self.D35, "stop")
        self.assertEqual(self.daemon_calls(), [])

    # Review fix for #58 to #60: /run/thimsy is group nano's to write, so the lock is in /run,
    # root's own. A link Nano's user put at the lock's old name is not opened (the open would make
    # the file it names, as root).
    @needs_links
    def test_the_lock_is_not_in_the_folder_nano_may_write(self) -> None:
        self.device("true", "1")
        os.symlink(posix(self.w.root / "storage/made-by-root"),
                   str(self.w.root / "run/thimsy/bluetooth.lock"))
        self.w.run(self.D35, "start")
        self.w.run(self.D35, "stop")
        self.assertFalse((self.w.root / "storage/made-by-root").exists())
        self.assertTrue((self.w.root / "run/thimsy-bluetooth.lock").is_file())

    # The pairings' folder is in the config folder, which nano may write: a link there is not
    # followed (bluetoothd would keep its link keys where it leads), and nothing starts.
    @needs_links
    def test_a_link_for_the_pairings_folder_starts_nothing(self) -> None:
        self.device("true", "1")
        other = self.w.root / "storage/elsewhere"
        other.mkdir(parents=True)
        os.chmod(str(other), 0o755)
        os.symlink(posix(other), str(self.w.root / "storage/.config/thimsy/bluetooth"))
        r = self.w.run(self.D35, "start", check=False)
        self.assertEqual(r.returncode, 1)
        self.assertEqual(self.daemon_calls(), [])
        self.assertEqual(other.stat().st_mode & 0o777, 0o755)
        self.assertIn("/storage/.config/thimsy/bluetooth is not root's own folder", self.w.boot_log())

    @unittest.skipUnless(os.name == "posix", "the shell's kill needs the processes' own pids")
    def test_stop_ends_bluetoothd_then_the_bus(self) -> None:
        # Two real processes stand in for the daemons, each noting its TERM; the fake /proc says
        # which daemon each is.
        log = self.w.root / "order.log"
        procs = []
        for name in ("bluetoothd", "dbus-daemon"):
            script = 'trap \'echo %s >> "%s"; exit 0\' TERM; while :; do sleep 0.05; done' % (
                name, posix(log))
            procs.append(subprocess.Popen(SH + ["-c", script]))
        try:
            time.sleep(0.5)
            self.w.write("run/bluetoothd.pid", "%d\n" % procs[0].pid)
            self.w.write("run/dbus-daemon.pid", "%d\n" % procs[1].pid)
            self.w.write("proc/%d/comm" % procs[0].pid, "bluetoothd\n")
            self.w.write("proc/%d/comm" % procs[1].pid, "dbus-daemon\n")
            self.w.run(self.D35, "stop")
            for p in procs:
                p.wait(timeout=10)
            self.assertEqual(log.read_text(encoding="utf-8").split(), ["bluetoothd", "dbus-daemon"])
        finally:
            for p in procs:
                if p.poll() is None:
                    p.kill()


    @unittest.skipUnless(os.name == "posix", "the shell's kill needs the processes' own pids")
    def test_a_pid_that_is_not_the_daemon_is_left_alone(self) -> None:
        # w5-linux-4: a daemon that died leaves its pidfile, and the pid may be another process's by
        # now. stop does not signal it, and start does not take it for bluetoothd.
        other = subprocess.Popen(["sleep", "60"])
        try:
            self.w.write("proc/%d/comm" % other.pid, "sleep\n")
            for pid in ("run/bluetoothd.pid", "run/dbus-daemon.pid"):
                self.w.write(pid, "%d\n" % other.pid)
            self.w.run(self.D35, "stop")
            time.sleep(0.3)
            self.assertIsNone(other.poll())
            for pid in ("run/bluetoothd.pid", "run/dbus-daemon.pid"):
                self.assertFalse((self.w.root / pid).exists(), pid)
            self.device("true", "1")
            for pid in ("run/bluetoothd.pid", "run/dbus-daemon.pid"):
                self.w.write(pid, "%d\n" % other.pid)
            self.w.run(self.D35, "start")
            end = time.monotonic() + 10
            while len(self.daemon_calls()) < 3 and time.monotonic() < end:
                time.sleep(0.05)
            self.assertEqual([t for t, _ in self.daemon_calls()], ["dbus-uuidgen", "dbus-daemon", "bluetoothd"])
            self.assertNotEqual(self.w.read("run/bluetoothd.pid").strip(), str(other.pid))
            self.assertIsNone(other.poll())
        finally:
            other.kill()
            other.wait()

    @unittest.skipUnless(os.name == "posix" and shutil.which("flock") is not None,
                         "needs flock(1) and fcntl")
    def test_one_start_or_stop_at_a_time(self) -> None:
        # w5-linux-5: rcD's start and Nano's switch may overlap. Each waits for the lock; start then
        # reads the switch again.
        import fcntl
        (self.w.bin / "flock").unlink()  # the real flock(1)
        self.device("true", "1")
        lock = self.w.root / "run/thimsy-bluetooth.lock"   # in /run, root's own (not /run/thimsy)
        with open(str(lock), "a") as held:
            fcntl.flock(held.fileno(), fcntl.LOCK_EX)
            start = self.w.popen(self.D35, "start")
            stop = self.w.popen(self.D35, "stop")
            time.sleep(0.7)
            self.assertIsNone(start.poll())
            self.assertIsNone(stop.poll())
            self.assertEqual(self.daemon_calls(), [])
            # The switch went off meanwhile (its stop is the one waiting).
            self.w.write("storage/.config/thimsy/persist.props", "persist.thimsy.bluetooth.enabled=0\n")
            fcntl.flock(held.fileno(), fcntl.LOCK_UN)
        self.assertEqual(start.wait(timeout=30), 0)
        self.assertEqual(stop.wait(timeout=30), 0)
        for p in (start, stop):
            p.stdout.close()
            p.stderr.close()
        self.assertEqual(self.daemon_calls(), [])
        self.assertFalse((self.w.root / "run/bluetoothd.pid").exists())

    def agent_calls(self):
        return [c["args"] for c in self.w.calls() if c["tool"] == "thimsy-btagent"]

    def test_the_pairing_agent_starts_after_bluetoothd(self) -> None:
        # BT-AGENT: thimsy-btagent after bluetoothd (it registers itself once bluetoothd is on the
        # bus), with its own pidfile; stop ends it first.
        self.device("true", "1")
        self.w.run(self.D35, "start")
        end = time.monotonic() + 10
        while not self.agent_calls() and time.monotonic() < end:
            time.sleep(0.05)
        self.assertEqual(self.agent_calls(), [[]])
        tools = [c["tool"] for c in self.w.calls() if c["tool"] in self.DAEMONS + ("thimsy-btagent",)]
        self.assertLess(tools.index("bluetoothd"), tools.index("thimsy-btagent"))
        self.assertTrue(self.w.read("run/thimsy-btagent.pid").strip().isdigit())
        self.w.run(self.D35, "stop")
        self.assertFalse((self.w.root / "run/thimsy-btagent.pid").exists())

    def test_without_the_agent_bluetooth_still_starts(self) -> None:
        (self.w.bin / "thimsy-btagent").unlink()
        self.device("true", "1")
        r = self.w.run(self.D35, "start", check=False)
        self.assertEqual(r.returncode, 0)
        self.assertIn("no thimsy-btagent on this image", self.w.boot_log())
        self.assertFalse((self.w.root / "run/thimsy-btagent.pid").exists())

    AUDIO = ("modprobe", "bluealsa", "thimsy-btaudio")

    def audio_calls(self):
        return [(c["tool"], c["args"]) for c in self.w.calls() if c["tool"] in self.AUDIO]

    def test_bluetooth_audio_after_the_agent(self) -> None:
        # AUDIO-BT: the loopback card, bluealsa as an A2DP source with OQ-A2DP's codecs, then
        # thimsy-btaudio; stop ends them first and removes the forwarder's key.
        self.device("true", "1")
        self.w.run(self.D35, "start")
        end = time.monotonic() + 10
        while "thimsy-btaudio" not in [t for t, _ in self.audio_calls()] and time.monotonic() < end:
            time.sleep(0.05)
        calls = self.audio_calls()
        self.assertEqual(calls[0], ("modprobe", ["snd-aloop", "index=7", "id=ThimsyBt", "pcm_substreams=1"]))
        self.assertEqual(calls[1], ("bluealsa", ["-p", "a2dp-source", "-c", "aptX", "-c", "aptX-HD", "-c", "LDAC",
                                                 "--ldac-abr", "--initial-volume=40"]))
        # The fake exits at once, as a bluealsa refusing a codec would: started again, SBC only.
        self.assertEqual(calls[2], ("bluealsa", ["-p", "a2dp-source", "--initial-volume=40"]))
        self.assertIn("bluealsa exited at once; starting it with SBC only", self.w.read("dev/kmsg"))
        self.assertEqual(calls[3], ("thimsy-btaudio", []))
        tools = [c["tool"] for c in self.w.calls() if c["tool"] in ("bluetoothd", "thimsy-btagent", "bluealsa")]
        self.assertLess(tools.index("bluetoothd"), tools.index("bluealsa"))
        self.assertLess(tools.index("thimsy-btagent"), tools.index("bluealsa"))
        self.assertTrue(self.w.read("run/thimsy-btaudio.pid").strip().isdigit())
        # A forwarder killed with its key left: stop removes the key too.
        self.w.write("run/thimsy/props/sys.thimsy.audio.a2dp", "1")
        self.w.run(self.D35, "stop")
        for rel in ("run/thimsy-btaudio.pid", "run/bluealsa.pid", "run/thimsy/props/sys.thimsy.audio.a2dp"):
            self.assertFalse((self.w.root / rel).exists(), rel)

    def test_the_loopback_card_is_device_json_s(self) -> None:
        # Shaped like the real ones: pretty-printed, the audio block nested.
        self.w.write("usr/share/thimsy/device.json",
                     '{\n  "id": "x",\n  "bluetooth": true,\n  "audio": {\n    "card_index": 1,\n'
                     '    "bt_card_index": 5\n  }\n}\n')
        self.device("true", "1")
        self.w.run(self.D35, "start")
        self.assertIn(("modprobe", ["snd-aloop", "index=5", "id=ThimsyBt", "pcm_substreams=1"]), self.audio_calls())
        self.w.run(self.D35, "stop")
        # Already there (a start after a stop): not loaded again.
        self.w.write("proc/asound/card5/id", "ThimsyBt\n")
        n = len([c for c in self.audio_calls() if c[0] == "modprobe"])
        self.w.run(self.D35, "start")
        self.assertEqual(len([c for c in self.audio_calls() if c[0] == "modprobe"]), n)
        self.w.run(self.D35, "stop")

    def test_without_bluealsa_bluetooth_starts_without_audio(self) -> None:
        (self.w.bin / "bluealsa").unlink()
        self.device("true", "1")
        r = self.w.run(self.D35, "start", check=False)
        self.assertEqual(r.returncode, 0)
        self.assertIn("no bluealsa on this image: Bluetooth without audio", self.w.boot_log())
        self.assertEqual(self.audio_calls(), [])
        self.w.run(self.D35, "stop")

    def boot_window(self, done: bool) -> None:
        self.w.write("run/thimsy/boot/deferred-start", "1.00\n")
        if done:
            self.w.write("run/thimsy/boot/deferred-done", "2.00\n")

    def test_airplane_mode_not_applied_keeps_bluetooth_off_at_boot(self) -> None:
        # S-2/airplane: stored by hand (the Radios seam's memory unset), at rcD's start.
        self.device("true", None)
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.airplane=1\npersist.thimsy.bluetooth.enabled=1\n")
        self.boot_window(done=False)
        r = self.w.run(self.D35, "start", check=False)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(self.daemon_calls(), [])
        self.assertIn("airplane mode is on and not applied: Bluetooth stays off at boot", self.w.boot_log())

    def test_bluetooth_turned_on_in_airplane_mode_starts(self) -> None:
        # The seam applied airplane mode (its memory set) and the user turned Bluetooth on during it,
        # as Android allows: it starts, at boot too.
        self.device("true", None)
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.airplane=1\npersist.thimsy.airplane.bluetooth=0\n"
                     "persist.thimsy.airplane.wifi=1\npersist.thimsy.bluetooth.enabled=1\n")
        self.boot_window(done=False)
        self.w.run(self.D35, "start")
        end = time.monotonic() + 10
        while len(self.daemon_calls()) < 3 and time.monotonic() < end:
            time.sleep(0.05)
        self.assertEqual([t for t, _ in self.daemon_calls()], ["dbus-uuidgen", "dbus-daemon", "bluetoothd"])
        self.w.run(self.D35, "stop")

    def test_nanos_switch_is_never_held_by_airplane_mode(self) -> None:
        # After the boot (rcD done), a start is Nano's switch: the user's choice wins.
        self.device("true", None)
        self.w.write("storage/.config/thimsy/persist.props",
                     "persist.thimsy.airplane=1\npersist.thimsy.bluetooth.enabled=1\n")
        self.boot_window(done=True)
        self.w.run(self.D35, "start")
        end = time.monotonic() + 10
        while len(self.daemon_calls()) < 3 and time.monotonic() < end:
            time.sleep(0.05)
        self.assertEqual([t for t, _ in self.daemon_calls()], ["dbus-uuidgen", "dbus-daemon", "bluetoothd"])
        self.assertNotIn("airplane mode", self.w.boot_log())
        self.w.run(self.D35, "stop")


@needs_sh
class TestStateLinks(unittest.TestCase):
    """post-build.d/15-state-links.sh: /var/lib/bluetooth links to the data partition, and
    /var/lib/dbus to the folder S00base makes for the bus's machine id."""

    SCRIPT = LINUX / "board/common/post-build.d/15-state-links.sh"
    LINK = "/storage/.config/thimsy/bluetooth"

    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="test-rcs-links-"))
        self.target = self.tmp / "target"
        self.target.mkdir()

    def tearDown(self) -> None:
        shutil.rmtree(str(self.tmp), ignore_errors=True)

    def run_part(self) -> subprocess.CompletedProcess:
        assert SH is not None
        return subprocess.run(SH + [posix(self.SCRIPT), posix(self.target)], stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, timeout=60)

    @needs_links
    def test_link_made_kept_and_replacing_an_empty_dir(self) -> None:
        (self.target / "var/lib/bluetooth").mkdir(parents=True)  # BlueZ's install makes one
        (self.target / "var/lib/dbus").mkdir()  # and D-Bus's
        for _ in range(2):  # re-runnable
            r = self.run_part()
            self.assertEqual(r.returncode, 0, r.stderr)
            for name, to in (("bluetooth", self.LINK), ("dbus", "/tmp/dbus")):
                p = self.target / "var/lib" / name
                self.assertTrue(os.path.islink(str(p)), name)
                self.assertEqual(os.readlink(str(p)), to)
        base = (LINUX / "board/common/rootfs-overlay" / INITD / "S00base").read_text(encoding="utf-8")
        self.assertIn('"$R/tmp/dbus"', base)

    def test_files_in_the_way_fail(self) -> None:
        d = self.target / "var/lib/bluetooth"
        d.mkdir(parents=True)
        write_lf(d / "settings", "x\n")
        r = self.run_part()
        self.assertNotEqual(r.returncode, 0)
        self.assertIn(b"would be hidden", r.stderr)


# --- D60firstboot -----------------------------------------------------------------

class TestTornGpt(unittest.TestCase):
    """device-safety-1: an sfdisk write cut off between the primary entries and the primary header
    leaves only the backup GPT valid. The kernel reads it only with "gpt" on its command line, rcK's
    TERM to everyone never reaches D60's sfdisk, and rcK waits for D60's lock before its KILL."""

    def test_kernel_falls_back_to_the_backup_gpt(self) -> None:
        sys.path.insert(0, str(LINUX / "tools"))
        try:
            import fit
        finally:
            sys.path.pop(0)
        self.assertIn(" gpt ", " %s " % fit.FAMILIES["rk3566"]["bootargs"])
        qemu = (LINUX / "board/qemu-aarch64-virt/run-qemu.sh").read_text(encoding="utf-8")
        self.assertRegex(qemu, r'cmdline="root=/dev/vda3 [^"]* gpt ')

    def test_rck_waits_before_it_signals_everyone(self) -> None:
        """The signals themselves are never sent from a test root, so their place is read; that the
        wait works is TestInitGlue's, and that D60 outlives a TERM TestD60FirstBoot's."""
        rck = (LINUX / "board/common/rootfs-overlay" / INITD / "rcK").read_text(encoding="utf-8")
        code = "\n".join(check_rcs.split_comment(line)[0] for line in rck.splitlines())
        self.assertLess(code.index('while [ -d "$R/run/thimsy/boot/firstboot.lock" ]'),
                        code.index('[ -n "$R" ] || end_programs'))
        for signal in ("\tpkill -KILL -x wpa_cli", "\tkill -TERM -1", "\tkill -KILL -1"):   # nowhere but in end_programs
            self.assertEqual(code.count(signal), 1)
            self.assertLess(code.index("end_programs() {"), code.index(signal))
            self.assertLess(code.index(signal), code.index("VERB= asked= closed="))

    def test_rck_asks_wpa_cli_first(self) -> None:
        """CU-SHUTDOWN-9: while wpa_supplicant still answers, so before anything that takes time, and never
        from a test root."""
        rck = (LINUX / "board/common/rootfs-overlay" / INITD / "rcK").read_text(encoding="utf-8")
        code = "\n".join(check_rcs.split_comment(line)[0].rstrip() for line in rck.splitlines())
        ask = '\n[ -n "$R" ] || ask_wpa_cli\n'
        self.assertEqual(code.count(ask), 1)
        main = code[code.index("VERB= asked= closed="):]
        for later in ('kill_group "$game"', "\nstop_copy\n", "D20sound", '|| end_programs'):
            self.assertLess(main.index(ask), main.index(later))


@needs_sh
class TestInitGlue(WorldCase):
    """rcS, rcD and rcK run whole, over stand-ins for the scripts they start."""

    LOCK = "run/thimsy/boot/firstboot.lock"

    def setUp(self) -> None:
        super().setUp()
        for d in ("run/thimsy/boot", "run/thimsy/log"):
            (self.w.root / d).mkdir(parents=True, exist_ok=True)
        initd = self.w.root / INITD
        self.scripts = sorted(initd.glob("S*")) + sorted((initd / "deferred").glob("D*"))
        for p in self.scripts:
            self.stand_in(p)

    def stand_in(self, path: Path, rc: int = 0) -> None:
        write_lf(path, '#!/bin/sh\necho "${0##*/} $1" >> "$THIMSY_ROOT/ran"\nexit %d\n' % rc)
        os.chmod(str(path), 0o755)

    def ran_now(self) -> List[str]:
        p = self.w.root / "ran"
        return p.read_text(encoding="utf-8").splitlines() if p.exists() else []

    def ran(self) -> List[str]:
        p = self.w.root / "ran"
        out = p.read_text(encoding="utf-8").splitlines() if p.exists() else []
        if p.exists():
            p.unlink()
        return out

    def test_rcs_order_and_a_failing_script(self) -> None:
        self.stand_in(self.w.root / INITD / "S02props", rc=1)
        self.w.run(INITD + "/rcS")
        self.assertEqual(self.ran(), [n + " start" for n in check_rcs.S_ORDER])
        self.assertIn("S02props failed (1)", self.w.boot_log())
        self.assertTrue((self.w.root / "run/thimsy/boot/rcs-done").exists())

    def test_rcd_starts_in_order(self) -> None:
        deferred = self.w.root / INITD / "deferred"
        self.stand_in(deferred / "D20sound", rc=1)
        self.w.run(INITD + "/rcD", "start")
        self.assertEqual(self.ran(), [n + " start" for n in check_rcs.D_ORDER])
        self.assertIn("D20sound start failed (1)", self.w.boot_log())
        self.assertTrue((self.w.root / "run/thimsy/boot/deferred-done").exists())
        self.assertNotIn("last shutdown", self.w.boot_log())
        self.assertEqual(self.w.run(INITD + "/rcD", "stop", check=False).returncode, 2)

    def test_rck_saves_the_sound_then_syncs_and_unmounts(self) -> None:
        # CU-SHUTDOWN: the other services are ended with every other program, not one after the other.
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n/dev/mmcblk1p4 /storage ext4 rw 0 0\n"
                                    "/dev/mmcblk1p6 /storage/AAAA-0001 exfat rw 0 0\n"
                                    "/dev/mmcblk1p6 /storage/AAAA-0001/sub exfat rw 0 0\n")
        self.w.run(INITD + "/rcK")
        self.assertEqual(self.ran(), ["D20sound stop"])
        self.assertEqual([(c["tool"], c["args"]) for c in self.w.calls()],
                         [("sync", []), ("umount", ["/storage/AAAA-0001/sub"]),
                          ("umount", ["/storage/AAAA-0001"]), ("umount", ["/storage"]), ("sync", [])])

    # CU-MEMORY: the swap area ends once every program has, and before its drive is unmounted.
    def swap(self, body: str) -> None:
        tool = self.w.root / "usr/libexec/thimsy/swap"
        write_lf(tool, "#!/bin/sh\nprintf 'thimsy-swap\\t\\t%s\\n' \"$*\" >> \"$THIMSY_FAKE_LOG\"\n" + body)
        os.chmod(str(tool), 0o755)
        (self.w.root / "run/thimsy-swap").mkdir(parents=True)

    def test_rck_ends_the_swap_area_before_the_drives(self) -> None:
        self.w.write("proc/mounts", "/dev/mmcblk1p4 /storage ext4 rw 0 0\n/dev/mmcblk1p6 /storage/AAAA-0001 exfat rw 0 0\n")
        self.swap("[ \"$(tail -n 1 \"$THIMSY_ROOT/ran\")\" = 'D20sound stop' ] || exit 1\n")
        self.w.run(INITD + "/rcK")
        self.assertEqual([(c["tool"], c["args"]) for c in self.w.calls()],
                         [("thimsy-swap", ["off"]), ("sync", []), ("umount", ["/storage/AAAA-0001"]),
                          ("umount", ["/storage"]), ("sync", [])])
        self.assertNotIn("thimsy-swap off:", self.w.boot_log())

    def test_rck_without_a_swap_area_asks_nothing(self) -> None:
        self.swap("")
        (self.w.root / "run/thimsy-swap").rmdir()
        self.w.run(INITD + "/rcK")
        self.assertNotIn("thimsy-swap", [c["tool"] for c in self.w.calls()])

    def test_rck_goes_on_when_the_swap_area_does_not_end(self) -> None:
        self.w.write("dev/kmsg", "")
        self.swap("echo 'error state=card why=swapoff: no memory'\nexit 1\n")
        self.w.run(INITD + "/rcK")
        self.assertIn("umount", [c["tool"] for c in self.w.calls()])
        self.assertIn("why=swapoff: no memory", self.w.read("dev/kmsg"))

    def test_rck_waits_for_the_swap_area_only_so_long(self) -> None:
        self.w.write("dev/kmsg", "")
        self.swap("exec sleep 8 > /dev/null 2>&1\n")
        began = time.monotonic()
        self.w.write("etc/thimsy/init.conf", "THIMSY_SWAP_OFF_TENTHS=5\n")
        p = self.w.popen(INITD + "/rcK")
        while "umount" not in [c["tool"] for c in self.w.calls()] and time.monotonic() < began + 60:
            time.sleep(0.05)
        self.assertLess(time.monotonic() - began, 7)
        p.communicate(timeout=60)
        self.assertIn("the swap area does not end", self.w.read("dev/kmsg"))

    # CU-SHUTDOWN: rcK ends the device itself, and each step's time reaches the next start's log.
    LAST = "storage/.config/thimsy/root/last-shutdown"

    def shutdown(self, line: str) -> None:
        self.w.write("proc/mounts", "/dev/mmcblk1p4 /storage ext4 rw 0 0\n/dev/mmcblk1p6 /storage/AAAA-0001 exfat rw 0 0\n")
        self.w.write("run/thimsy/boot/shutdown", line)
        (self.w.root / self.LAST).parent.mkdir(parents=True, exist_ok=True)

    def test_rck_ends_the_device_once_all_is_closed(self) -> None:
        for verb in ("poweroff", "reboot"):
            with self.subTest(verb):
                self.w.log.unlink(missing_ok=True)
                self.shutdown(verb + " 1.00 1.10\n")
                self.w.write("sys/class/backlight/panel/brightness", "128\n")
                self.w.run(INITD + "/rcK")
                self.assertEqual([(c["tool"], c["args"]) for c in self.w.calls()],
                                 [("sync", []), ("umount", ["/storage/AAAA-0001"]), ("umount", ["/storage"]),
                                  ("sync", []), (verb, ["-f"])])
                self.assertEqual(self.w.read("sys/class/backlight/panel/brightness"), "0\n")

    def test_rck_turns_quick_rcu_on_before_anything_else(self) -> None:
        # CU-SHUTDOWN-11. The first script rcK runs sees it on.
        self.w.write("sys/kernel/rcu_expedited", "0\n")
        write_lf(self.w.root / INITD / "deferred/D20sound",
                 '#!/bin/sh\ncat "$THIMSY_ROOT/sys/kernel/rcu_expedited" > "$THIMSY_ROOT/rcu-seen"\n')
        self.w.run(INITD + "/rcK")
        self.assertEqual(self.w.read("rcu-seen"), "1\n")
        self.assertEqual(self.w.read("sys/kernel/rcu_expedited"), "1\n")

    def test_rck_without_quick_rcu_in_the_kernel_makes_no_file(self) -> None:
        self.assertFalse((self.w.root / "sys/kernel/rcu_expedited").exists())
        r = self.w.run(INITD + "/rcK")
        self.assertFalse((self.w.root / "sys/kernel/rcu_expedited").exists())
        self.assertEqual(r.returncode, 0)

    def test_rck_leaves_an_end_it_was_not_told_to_init(self) -> None:
        # "reboot" at a root shell, Ctrl-Alt-Del, or a file that says something else.
        for line in (None, "halt 1.00 1.10\n", "\n"):
            with self.subTest(line):
                self.w.log.unlink(missing_ok=True)
                self.shutdown(line or "")
                if line is None:
                    (self.w.root / "run/thimsy/boot/shutdown").unlink()
                self.w.run(INITD + "/rcK")
                self.assertEqual([c["tool"] for c in self.w.calls()], ["sync", "umount", "umount", "sync"])

    def test_the_next_start_logs_the_steps_once(self) -> None:
        self.w.write("dev/kmsg", "")
        self.shutdown("poweroff 1.02 1.04\n")   # /proc/uptime stays at 1.25 here
        self.w.run(INITD + "/rcK")
        # When it was asked for, and the time since: with the kernel's own end, all of the shutdown.
        head = "poweroff at 1.25 s, asked for at 1.02 s (0.23 s): games closed 0.02, "
        self.assertEqual(self.w.read(self.LAST), head + "init 0.21, sound 0.00, "
                         "programs 0.00, written 0.00, drives 0.00\n")
        self.assertIn("<4>thimsy: rcK done: " + head, self.w.read("dev/kmsg"))
        self.assertIn(", data partition 0.00", self.w.read("dev/kmsg"))
        kept = self.w.read(self.LAST).strip()
        self.w.run(INITD + "/rcD", "start")
        self.assertEqual(self.w.boot_log().count("rcD: last shutdown: " + kept), 1)
        self.assertFalse((self.w.root / self.LAST).exists())
        self.w.run(INITD + "/rcD", "start")
        self.assertEqual(self.w.boot_log().count("last shutdown"), 1)

    def test_an_end_nobody_timed_has_no_request(self) -> None:
        # "reboot" at a root shell leaves no file, and an old or cut one may lack the time.
        for line in (None, "reboot\n", "reboot x 1.10\n"):
            with self.subTest(line):
                self.shutdown(line or "")
                if line is None:
                    (self.w.root / "run/thimsy/boot/shutdown").unlink()
                self.w.run(INITD + "/rcK")
                self.assertTrue(self.w.read(self.LAST).startswith(("reboot" if line else "shutdown") + " at 1.25 s: "),
                                self.w.read(self.LAST))

    def test_which_programs_a_shutdown_waits_for(self) -> None:
        rck = (LINUX / "board/common/rootfs-overlay" / INITD / "rcK").read_text(encoding="utf-8")
        body = rck[rck.index("programs_left() {"):]
        body = body[:body.index("\n}\n") + 3]
        write_lf(self.w.root / "left", '#!/bin/sh\nR=$THIMSY_ROOT\n' + body
                 + 'if programs_left $(cat "$R/how"); then echo "$LEFT" > "$R/left.out"; else echo none > "$R/left.out"; fi\n')
        os.chmod(str(self.w.root / "left"), 0o755)

        def left(how: str = "", **stats: str) -> str:
            self.w.write("how", how)
            shutil.rmtree(str(self.w.root / "proc"))
            for pid, stat in dict({"p1": "1 (init) S 0 1", "p2": "2 (kthreadd) S 0 0"}, **stats).items():
                self.w.write("proc/%s/stat" % pid[1:], stat + "\n")
            self.w.run("left")
            return self.w.read("left.out").strip()

        self.assertEqual(left(), "none")
        self.assertEqual(left(p70="70 (kworker/0:1 (x) y) I 2 0"), "none")
        self.assertEqual(left(p99901="99901 (thimsy-nano) Z 200 5"), "none")   # ended, not collected yet
        self.assertEqual(left(p99901="99901 (thimsy-nano) R 200 5"), "thimsy-nano")
        self.assertEqual(left(p99902="99902 (Web Content) D 1 5"), "Web Content")
        # CU-SHUTDOWN-13: one is enough to wait on, everyone is named at the limit.
        three = {"p99901": "99901 (thimsy-nano) R 200 5", "p99902": "99902 (Web Content) D 1 5",
                 "p99903": "99903 (gone) Z 200 5", "p99904": "99904 (sshd) S 1 5", "p70": "70 (irq/7 x) S 2 0"}
        self.assertEqual(left(**three), "thimsy-nano")
        self.assertEqual(left("all", **three), "thimsy-nano, Web Content, sshd")
        self.assertEqual(left("all"), "none")
        many = {"p%d" % n: "%d (p%d) S 1 5" % (n, n) for n in range(99901, 99924)}
        self.assertEqual(left("all", **many), ", ".join("p%d" % n for n in range(99901, 99921)) + " and 3 more")

    def end_programs(self, look: int, ends_on: str = "", after: int = 0,
                     others: Sequence[str] = ()) -> Tuple[List[str], str, int]:
        """rcK's end_programs over a fake /proc with one program, "stuck": the signals sent, what the step
        is called, and the hundredths of a second it took. One look with its sleep takes `look` of them.
        The program goes `after` looks behind the signal ends_on, or never; `others` never go."""
        rck = (LINUX / "board/common/rootfs-overlay" / INITD / "rcK").read_text(encoding="utf-8")
        functions = rck[rck.index("centis() {"):rck.index("VERB= asked= closed=")]
        # kill and sleep are the test's own. Should the shell take its own kill all the same, it ends
        # before a signal goes to the programs of the computer that runs the test.
        write_lf(self.w.root / "end", '''#!/bin/sh
. "$THIMSY_ROOT/usr/share/thimsy/init/lib.sh"
%s
now=10000 goes=
tick() { printf '%%d.%%02d 1.00\\n' $((now / 100)) $((now %% 100)) > "$R/proc/uptime"; }
gone() { if [ "$goes" = 0 ]; then rm -rf "$R/proc/70"; fi; }
pkill() { :; }
kill() {
	[ "$1" != -0 ] || return 0
	echo "$*" >> "$R/signals"
	if [ "$1" = "%s" ]; then goes=%d; gone; fi
}
sleep() {
	now=$((now + %d))
	tick
	if [ -n "$goes" ]; then goes=$((goes - 1)); gone; fi
}
kill -0 stand-in 2>/dev/null || exit 3
: > "$R/signals"
tick
end_programs
echo "$((now - 10000)) $ENDED" > "$R/end.out"
''' % (functions, ends_on, after, look))
        os.chmod(str(self.w.root / "end"), 0o755)
        shutil.rmtree(str(self.w.root / "proc"))
        self.w.write("proc/1/stat", "1 (init) S 0 1\n")
        self.w.write("proc/70/stat", "70 (stuck) S 1 70\n")
        for n, name in enumerate(others, 71):
            self.w.write("proc/%d/stat" % n, "%d (%s) S 1 70\n" % (n, name))
        self.w.write("signals", "")
        self.w.run("end")
        took, name = self.w.read("end.out").strip().split(" ", 1)
        return self.w.read("signals").splitlines(), name, int(took)

    def test_a_program_that_ends_by_itself_is_waited_for_no_longer(self) -> None:
        both = ["-TERM -1", "-KILL -1"]   # the KILL is for what may have started behind the last look
        self.assertEqual(self.end_programs(9, "-TERM", 0), (both, "programs", 0))
        self.assertEqual(self.end_programs(9, "-TERM", 3), (both, "programs (last stuck)", 27))

    def test_a_program_that_stays_is_killed_after_five_seconds(self) -> None:
        # 0.09 s a look, as on the RG ARC-D: a count of 100 looks would be 9 s. One look more at most.
        both = ["-TERM -1", "-KILL -1"]
        self.assertEqual(self.end_programs(9, "-KILL", 0), (both, "programs (stuck killed)", 504))
        # Its end is waited for before the drives are closed.
        self.assertEqual(self.end_programs(9, "-KILL", 2), (both, "programs (stuck killed)", 522))

    def test_a_program_that_needs_four_seconds_to_save_is_not_killed(self) -> None:
        self.assertEqual(self.end_programs(9, "-TERM", 45), (["-TERM -1", "-KILL -1"], "programs (last stuck)", 405))

    def test_everyone_left_at_the_limit_is_named(self) -> None:
        # CU-SHUTDOWN-13: "wpa_cli killed" did not say whether it was the only one.
        self.assertEqual(self.end_programs(9, others=("wpa_cli", "Web Content"))[1],
                         "programs (stuck, wpa_cli, Web Content killed)")

    # One by hand or without its file is still killed before the 5 s begin (CU-SHUTDOWN-8).
    EVERYONE = ["pkill -KILL -x wpa_cli", "-TERM -1", "-KILL -1"]

    def wpa_cli(self, pidfile: Optional[str], name: str = "wpa_cli") -> List[str]:
        """The signals of rcK's two orders to wpa_cli and the shared TERM, with process 71 called `name`."""
        rck = (LINUX / "board/common/rootfs-overlay" / INITD / "rcK").read_text(encoding="utf-8")
        functions = rck[rck.index("centis() {"):rck.index("VERB= asked= closed=")]
        write_lf(self.w.root / "ask", '''#!/bin/sh
. "$THIMSY_ROOT/usr/share/thimsy/init/lib.sh"
%s
kill() { echo "$*" >> "$R/signals"; }
pkill() { echo "pkill $*" >> "$R/signals"; }
kill -0 stand-in 2>/dev/null
grep -q "^-0 stand-in$" "$R/signals" || exit 3
: > "$R/signals"
ask_wpa_cli
end_programs
''' % functions)
        os.chmod(str(self.w.root / "ask"), 0o755)
        shutil.rmtree(str(self.w.root / "proc"))
        self.w.write("proc/uptime", "100.00 1.00\n")
        self.w.write("proc/71/comm", name + "\n")
        self.w.write("signals", "")
        (self.w.root / "run/wpa_cli.pid").unlink(missing_ok=True)
        if pidfile is not None:
            self.w.write("run/wpa_cli.pid", pidfile)
        self.w.run("ask")
        return self.w.read("signals").splitlines()

    def test_wpa_cli_is_asked_and_then_killed_before_the_others_are_asked(self) -> None:
        # CU-SHUTDOWN-9. It stays, as with a wpa_supplicant that does not answer (still connecting, hung).
        self.assertEqual(self.wpa_cli("71\n"), ["-TERM 71"] + self.EVERYONE)

    def test_only_wpa_cli_itself_gets_wpa_clis_signals(self) -> None:
        both = self.EVERYONE
        # Wi-Fi is off, or it has not written its number yet: the KILL by name is for that one.
        self.assertEqual(self.wpa_cli(None), both)
        self.assertEqual(self.wpa_cli("72\n"), both)                      # a file it left
        self.assertEqual(self.wpa_cli("71\n", "wpa_supplicant"), both)    # the number is another program's now
        self.assertEqual(self.wpa_cli("71\n", "wpa_cli_x"), both)
        for text in ("", "\n", "0\n", "1\n", "-1\n", "71 72\n", "x\n"):
            with self.subTest(text):
                self.assertEqual(self.wpa_cli(text), both)

    def test_a_program_no_signal_ends_holds_the_shutdown_six_seconds(self) -> None:
        both = ["-TERM -1", "-KILL -1"]
        self.assertEqual(self.end_programs(9), (both, "programs (stuck killed)", 504 + 108))
        # A slow look (a busy card) and a clock that stands still end it as well.
        self.assertEqual(self.end_programs(200), (both, "programs (stuck killed)", 600 + 200))
        self.assertEqual(self.end_programs(0), (both, "programs (stuck killed)", 0))

    def test_rck_makes_a_busy_mount_read_only(self) -> None:
        self.w.run(INITD + "/rcK", env={"THIMSY_FAKE_FAIL": "umount"})
        self.assertIn(("mount", ["-o", "remount,ro", "/storage"]),
                      [(c["tool"], c["args"]) for c in self.w.calls()])

    def test_rck_waits_for_the_first_boots_lock(self) -> None:
        lock = self.w.root / self.LOCK
        lock.mkdir(parents=True)
        p = self.w.popen(INITD + "/rcK")
        try:
            end = time.monotonic() + 60
            while "waiting for D60firstboot" not in self.w.boot_log() and time.monotonic() < end:
                time.sleep(0.05)
            self.assertIn("waiting for D60firstboot", self.w.boot_log())
            self.assertIsNone(p.poll())
            self.assertEqual(self.w.calls(), [], "nothing synced or unmounted while D60 writes")
            # Told at once, before the mixer, and at each look: rcD may have started it only just now.
            while self.ran_now().count("D60firstboot stop") < 3 and time.monotonic() < end:
                time.sleep(0.05)
            self.assertEqual(self.ran_now()[:4], ["D60firstboot stop", "D20sound stop"] + ["D60firstboot stop"] * 2)
            lock.rmdir()
            p.communicate(timeout=60)
        finally:
            if p.poll() is None:
                p.kill()
                p.communicate()
        self.assertEqual(p.returncode, 0)
        self.assertIn("umount", [c["tool"] for c in self.w.calls()])


@needs_sh
class D60Case(WorldCase):
    """D60firstboot's world: the standard disks, booted from mmcblk1."""

    D60 = INITD + "/deferred/D60firstboot"

    def setUp(self) -> None:
        super().setUp()
        self.w.standard()
        self.w.cmdline("root=PARTUUID=11111111-0000-4000-8000-000000000003")
        self.w.mounted_root("179:19")
        self.others = {n: self.w.disk_bytes(n) for n in ("mmcblk0", "mmcblk2")}

    def writes(self) -> List[List[str]]:
        """The GPT and mkfs writes. Each sfdisk one is told not to have the kernel read the
        table again (CU-FIRST-BOOT-5), which is left out here."""
        out = []
        for c in self.w.calls():
            if c["tool"] not in ("sfdisk", "mkfs.exfat") or c["args"][:1] == ["--dump"] or c.get("note") == "no power":
                continue
            args = list(c["args"])
            if c["tool"] == "sfdisk":
                self.assertEqual(args.pop(0), "--no-tell-kernel", c)
            out.append(args)
        return out

    def steps(self) -> List[str]:
        """The writes by kind: guid, relocate, create, mkfs, retype (games), retire (info)."""
        out = []
        for args in self.writes():
            if "--disk-id" in args or "--part-uuid" in args:
                out.append("guid")
            elif "--part-type" in args:
                out.append("retire" if args[args.index("--part-type") + 2] == "5" else "retype")
            else:
                kinds = {"--relocate": "relocate", "-N": "create", "-L": "mkfs"}
                out.append(next(kinds[a] for a in args if a in kinds))
        return out

    def assert_others_untouched(self) -> None:
        for n, data in self.others.items():
            self.assertEqual(self.w.disk_bytes(n), data, "%s changed" % n)
        self.assertNoCallMentions("mmcblk0", "mmcblk2")

    def assert_invariant(self) -> None:
        """No basic-data entry without a complete filesystem."""
        for name in ("mmcblk1",):
            for key, p in self.w.disk(name)["parts"].items():
                if p["type"] == BASICDATA:
                    self.assertTrue(p["fs"] and p["fs"]["complete"],
                                    "entry %s is basic data without a filesystem" % key)

    def assert_done(self) -> None:
        d = self.w.disk("mmcblk1")
        self.assertEqual(sorted(d["parts"], key=int), ["1", "2", "3", "4", "5", "6"])
        p6 = d["parts"]["6"]
        info = d["parts"]["5"]
        self.assertEqual(p6["type"], BASICDATA)
        self.assertEqual(p6["name"], "games")
        self.assertEqual(p6["fs"], {"type": "exfat", "label": "THIMSY", "complete": True})
        self.assertGreaterEqual(p6["start"], info["start"] + info["size"])
        self.assertEqual(p6["start"] % MIB, 0)
        # GAP_MIB after info: the image ends 1 MiB after info (device-safety-2).
        self.assertEqual(p6["start"], GAMES_START)
        self.assertEqual(d["last_lba"], d["size_sectors"] - 34)
        card_end = (d["size_sectors"] - 34 + 1) // MIB * MIB
        self.assertEqual(p6["start"] + p6["size"], card_end)  # the rest of the card
        self.assertLessEqual(p6["start"] + p6["size"] - 1, d["last_lba"])
        # info (OA-2) is retired: games is the one entry vold mounts; its FAT stays.
        self.assertEqual((info["name"], info["type"], info["fs"]), ("info", RESERVED, INFO_FS))
        self.assertEqual([k for k, p in d["parts"].items() if p["type"] == BASICDATA], ["6"])
        for k in "1234":
            self.assertIsNone(d["parts"][k]["fs"])
        self.assert_others_untouched()


@needs_sh
class TestD60FirstBoot(D60Case):
    def test_first_boot(self) -> None:
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assertEqual(self.steps(), ["relocate", "create", "mkfs", "retype", "retire"])
        self.assertEqual(self.writes()[1], ["--force", "-N", "6", "/dev/mmcblk1"])
        self.assertEqual(self.writes()[2], ["-L", "THIMSY", "/dev/mmcblk1p6"])
        self.assertEqual(self.writes()[3][:3], ["--part-type", "/dev/mmcblk1", "6"])
        self.assertEqual(self.writes()[4], ["--part-type", "/dev/mmcblk1", "5", RESERVED.lower()])
        # The filesystem is on the card before the entry says there is one.
        order = [c["tool"] if c["tool"] != "sfdisk" else [a for a in c["args"] if a != "--no-tell-kernel"][0]
                 for c in self.w.calls()]
        self.assertIn("sync", order[order.index("mkfs.exfat"):order.index("--part-type")])
        self.assertEqual(self.w.read("sys/class/block/mmcblk1p6/uevent"), "change\n")
        self.assertIn("games partition mmcblk1p6 ready", self.w.read("dev/kmsg"))

    def test_the_kernel_is_given_entry_6_alone(self) -> None:
        """CU-FIRST-BOOT-5: with root and /storage mounted the kernel does not read the table
        again, so the drive is made at the first boot only because partx adds entry 6."""
        before = {n: self.w.read("sys/class/block/mmcblk1p%d/uevent" % n) for n in range(1, 6)}
        self.assertFalse((self.w.root / "dev/mmcblk1p6").exists())
        self.w.run(self.D60, "start")
        partx = [c["args"] for c in self.w.calls() if c["tool"] == "partx"]
        self.assertEqual(partx, [["--add", "--nr", "6", "/dev/mmcblk1"]])
        tools = [c["tool"] for c in self.w.calls()]
        self.assertLess(tools.index("partx"), tools.index("mkfs.exfat"))
        self.assertEqual(self.w.read("sys/class/block/mmcblk1p6/start"), "%d\n" % GAMES_START)
        for n, text in before.items():
            self.assertEqual(self.w.read("sys/class/block/mmcblk1p%d/uevent" % n), text)

    def test_a_kernel_that_refuses_entry_6_finishes_at_the_next_boot(self) -> None:
        self.w.run(self.D60, "start", env={"THIMSY_FAKE_FAIL": "partx"})
        self.assertEqual(self.steps(), ["relocate", "create"])
        p6 = self.w.disk("mmcblk1")["parts"]["6"]
        self.assertEqual((p6["type"], p6["name"], p6["fs"]), (RESERVED, "games", None))
        self.assertIn("finishing at the next boot", self.w.read("dev/kmsg"))
        self.assertEqual(self.w.read("run/thimsy/boot/setup.log"),
                         "The games drive will be ready after a restart.\n")
        self.assert_invariant()
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(self.D60, "start")
        self.assertEqual(self.steps(), ["mkfs", "retype", "retire"])
        self.assertNotIn("partx", [c["tool"] for c in self.w.calls()])   # the kernel read it at the boot
        self.assert_done()

    def test_a_partition_6_the_kernel_has_elsewhere_is_not_formatted(self) -> None:
        """A node left from another table is another part of the card."""
        self.w.write("dev/mmcblk1p6", json.dumps({"kind": "part", "disk": "mmcblk1", "n": 6}))
        self.w.write("sys/class/block/mmcblk1p6/start", "%d\n" % DATA_END)
        self.w.run(self.D60, "start")
        self.assertEqual(self.steps(), ["relocate", "create"])
        self.assertIn("finishing at the next boot", self.w.read("dev/kmsg"))
        self.w.clear_calls()
        shutil.rmtree(str(self.w.root / "sys/class/block/mmcblk1p6"))
        self.w.reboot()
        self.w.run(self.D60, "start")
        self.assert_done()

    def test_an_nvme_disk(self) -> None:
        """Entry 6 of a disk whose name ends in a digit has a p before its number."""
        parts = image_parts("33333333")
        self.w.add_disk("nvme0n1", 64, None, parts, 16 * 1024 * MIB, last_lba=IMAGE_SECTORS - 34)
        self.w.mounted_root("179:67")
        self.w.run(self.D60, "start")
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "partx"],
                         [["--add", "--nr", "6", "/dev/nvme0n1"]])
        self.assertIn(["-L", "THIMSY", "/dev/nvme0n1p6"], self.writes())
        self.assertEqual(self.w.disk("nvme0n1")["parts"]["6"]["type"], BASICDATA)

    # CU-REVIEW-48: the lock, probe and seed names are in boot/, root's own folder, not in
    # /run/thimsy, which nano may write. Names planted at the old place (a lock folder that would
    # have read as "already running" for good, probe and seed links) are not used and not
    # followed, and the boot/ names are gone when the run ends.
    @needs_links
    def test_planted_names_in_run_thimsy_do_not_stop_the_first_boot(self) -> None:
        run = self.w.root / "run/thimsy"
        (run / "firstboot.lock").mkdir(parents=True)
        victim = self.w.root / "victim"
        write_lf(victim, "keep\n")
        os.symlink(str(victim), str(run / "firstboot.probe"))
        elsewhere = self.w.root / "elsewhere"
        elsewhere.mkdir()
        os.symlink(str(elsewhere), str(run / "firstboot.seed"))
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assertNotIn("already running", self.w.boot_log())
        self.assertEqual(victim.read_text(encoding="utf-8"), "keep\n")
        self.assertEqual(list(elsewhere.iterdir()), [])
        for name in ("firstboot.lock", "firstboot.probe", "firstboot.seed"):
            self.assertFalse((run / "boot" / name).exists(), name)
        d60 = (LINUX / "board/common/rootfs-overlay" / INITD / "deferred/D60firstboot").read_text(
            encoding="utf-8")
        for var in ("LOCK", "PROBE", "SEED"):
            self.assertIn("%s=$R/run/thimsy/boot/firstboot." % var, d60, var)

    def test_a_term_while_the_table_is_written_is_ignored(self) -> None:
        """device-safety-1: rcK's TERM reaches D60 while its sfdisk writes. Each sfdisk here sends it to
        the shell that ran it, and the first boot still ends whole."""
        real = self.w.bin / "sfdisk.real"
        (self.w.bin / "sfdisk").rename(real)
        write_lf(self.w.bin / "sfdisk", '#!/bin/sh\nkill -TERM "$PPID"\necho sent >> "%s"\n'
                 'exec "%s" "$@"\n' % (posix(self.w.tmp / "sent"), posix(real)))
        os.chmod(str(self.w.bin / "sfdisk"), 0o755)
        self.w.run(self.D60, "start")
        self.assertGreater(len((self.w.tmp / "sent").read_text().split()), 3)
        self.assert_done()

    def test_second_run_changes_nothing(self) -> None:
        self.w.run(self.D60, "start")
        before = self.w.disk_bytes("mmcblk1")
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(self.D60, "start")
        self.assertEqual(self.writes(), [])
        self.assertEqual(self.w.disk_bytes("mmcblk1"), before)

    def test_uses_the_disk_s00base_saved(self) -> None:
        self.w.mounted_root(None)
        self.w.cmdline("root=/dev/mmcblk2p3")  # would point elsewhere
        self.w.write("run/thimsy/bootdisk", "BOOT_DISK=mmcblk1\nROOT_PART=mmcblk1p3\n"
                     "DATA_PART=mmcblk1p4\nBOOT_HOW=mountinfo\nBOOT_EMMC=0\n")
        self.w.run(self.D60, "start")
        self.assert_done()

    def test_power_cut_at_every_step(self) -> None:
        cases = [(s, m) for s in ("relocate", "create", "mkfs", "retype", "retire")
                 for m in ("before", "after")] + [("mkfs", "torn")]
        for step, mode in cases:
            with self.subTest(step=step, mode=mode):
                w = World(Path(tempfile.mkdtemp(prefix="test-rcs-cut-")))
                self.addCleanup(shutil.rmtree, str(w.tmp), True)
                self.w = w
                w.standard()
                w.cmdline("root=PARTUUID=11111111-0000-4000-8000-000000000003")
                w.mounted_root("179:19")
                self.others = {n: w.disk_bytes(n) for n in ("mmcblk0", "mmcblk2")}
                w.run(self.D60, "start", env={"THIMSY_FAKE_POWERCUT": "%s:%s" % (step, mode)},
                      check=False)
                self.assertTrue((w.root / ".powercut").exists(), "the cut did not happen")
                self.assert_invariant()
                w.reboot()
                w.run(self.D60, "start")
                self.assert_done()
                self.assert_invariant()
                w.clear_calls()
                w.reboot()
                w.run(self.D60, "start")
                self.assertEqual(self.writes(), [])

    def test_power_cut_twice(self) -> None:
        for step in ("create", "mkfs"):
            self.w.run(self.D60, "start", env={"THIMSY_FAKE_POWERCUT": step + ":after"},
                       check=False)
            self.assert_invariant()
            self.w.reboot()
        self.w.run(self.D60, "start")
        self.assert_done()

    def test_emmc_boot_disk(self) -> None:
        self.w.mounted_root("179:4")
        self.w.run(self.D60, "start")
        self.assertEqual([c for c in self.w.calls() if c["tool"] == "sfdisk"], [])
        self.assertEqual(self.writes(), [])
        self.assert_others_untouched()

    def test_entry6_not_ours_is_left_alone(self) -> None:
        """...and info stays as it is (basic data), since games is not Thimsy's. A name that only
        begins with "games" and a comma is another name, and is not formatted."""
        for typ, name in ((BASICDATA, "mystuff"), (LINUX_DATA, "games"), (RESERVED, "other"),
                          (RESERVED, "games,backup")):
            with self.subTest(typ=typ, name=name):
                d = self.w.disk("mmcblk1")
                d["parts"]["6"] = {"start": IMAGE_END, "size": 512 * MIB, "type": typ,
                                   "uuid": "66666666-0000-4000-8000-000000000006", "name": name,
                                   "fs": {"type": "exfat", "label": "X", "complete": True}}
                fake.save_disk(self.w.root, d)
                before = self.w.disk_bytes("mmcblk1")
                self.w.clear_calls()
                self.w.reboot()
                self.w.run(self.D60, "start")
                self.assertEqual(self.writes(), [])
                self.assertEqual(self.w.disk_bytes("mmcblk1"), before)

    def test_only_thimsys_info_is_retired(self) -> None:
        """With games ready, entry 5 is retyped only when its whole name is info: "info,old" is
        the user's own drive and stays one. Attributes after the name (Windows sets GUID:63 when
        the drive letter is taken away) change nothing."""
        self.w.run(self.D60, "start")
        for name, want in (("info,old", []), ("info", ["retire"])):
            with self.subTest(name=name):
                d = self.w.disk("mmcblk1")
                d["parts"]["5"].update(name=name, type=BASICDATA, attrs="GUID:63")
                fake.save_disk(self.w.root, d)
                self.w.clear_calls()
                self.w.reboot()
                self.w.run(self.D60, "start")
                self.assertEqual(self.steps(), want)
        self.assert_done()

    def test_no_room(self) -> None:
        d = self.w.disk("mmcblk1")
        d["size_sectors"] = IMAGE_END + 40 * MIB
        d["last_lba"] = d["size_sectors"] - 34
        fake.save_disk(self.w.root, d)
        self.w.reboot()
        self.w.run(self.D60, "start")
        self.assertEqual(self.writes(), [])
        self.assertIn("no games partition", self.w.boot_log())

    def test_sd_named_disk_and_4k_sectors(self) -> None:
        """A USB reader (sdX names, no device/type) with 4096-byte sectors."""
        w = World(Path(tempfile.mkdtemp(prefix="test-rcs-sd-")))
        self.addCleanup(shutil.rmtree, str(w.tmp), True)
        self.w = w
        parts = image_parts("33333333")
        for p in parts.values():
            p["start"] //= 8
            p["size"] //= 8
        w.add_disk("sda", 0, None, parts, 8 * 1024 * MIB // 8, last_lba=IMAGE_END // 8 + 256)
        d = w.disk("sda")
        d["sector_size"] = 4096
        d["major"] = 8
        fake.save_disk(w.root, d)
        fake.sync_kernel_view(w.root, "sda")
        w.cmdline("root=/dev/sda3")
        w.mounted_root(None)
        self.others = {}
        w.run(self.D60, "start")
        d = w.disk("sda")
        self.assertEqual(d["parts"]["6"]["type"], BASICDATA)
        self.assertEqual(d["parts"]["6"]["start"] % 256, 0)  # 1 MiB in 4 KiB sectors
        self.assertEqual(d["parts"]["5"]["type"], RESERVED)
        self.assertIn(["-L", "THIMSY", "/dev/sda6"], self.writes())


@needs_sh
class TestD60Readopt(D60Case):
    """device-safety-2: the image written again over a used Thimsy card. The card's bytes are a
    sparse file (rcs_fake_tool.image_path) that the fake dd reads and the fake mkfs.exfat
    writes a small exFAT into."""

    MARK = b"a saved game, not to be lost"

    def setUp(self) -> None:
        super().setUp()
        self.img = self.with_bytes(self.w)

    def with_bytes(self, w: "World") -> Path:
        img = fake.image_path(w.root, "mmcblk1")
        if not fake.make_sparse(img, w.disk("mmcblk1")["size_sectors"] * 512):
            self.skipTest("this filesystem cannot make sparse files")
        return img

    def rewrite_image(self, w: Optional["World"] = None) -> None:
        """Write the image again: entries 1 to 5 (info basic data again) and the backup GPT
        at the image's end, in its last 33 sectors; every byte after the image stays."""
        w = w or self.w
        d = w.disk("mmcblk1")
        d["parts"] = image_parts("11111111")
        d["last_lba"] = IMAGE_SECTORS - 34
        fake.save_disk(w.root, d)
        fake.patch_bytes(fake.image_path(w.root, "mmcblk1"), (IMAGE_SECTORS - 33) * 512,
                         b"\xa5" * 33 * 512)
        w.clear_calls()
        w.reboot()

    def library(self, w: Optional["World"] = None) -> Dict[str, Any]:
        """A first boot that makes the library, and a saved game in it."""
        w = w or self.w
        w.run(self.D60, "start")
        p6 = w.disk("mmcblk1")["parts"]["6"]
        fake.patch_bytes(fake.image_path(w.root, "mmcblk1"),
                         (p6["start"] + 300 * MIB) * 512, self.MARK)
        return p6

    def assert_kept(self, lib: Dict[str, Any], w: Optional["World"] = None) -> None:
        w = w or self.w
        img = fake.image_path(w.root, "mmcblk1")
        now = w.disk("mmcblk1")["parts"]["6"]
        self.assertEqual((now["start"], now["size"], now["type"], now["name"]),
                         (lib["start"], lib["size"], BASICDATA, "games"))
        self.assertEqual(fake.read_bytes(img, (lib["start"] + 300 * MIB) * 512, len(self.MARK)),
                         self.MARK)
        self.assertEqual(fake.sniff_exfat(img, lib["start"] * 512),
                         {"type": "exfat", "label": "THIMSY", "complete": True})

    def test_layout_leaves_the_boot_region(self) -> None:
        """The image's last byte is 1 MiB before games, so its backup GPT misses the exFAT's
        main and backup boot regions (sectors 0 to 23)."""
        self.assertEqual(IMAGE_SECTORS, IMAGE_END + MIB)
        self.assertLessEqual(IMAGE_SECTORS + MIB, GAMES_START)
        lib = self.library()
        boot = fake.read_bytes(self.img, lib["start"] * 512, 24 * 512)
        self.rewrite_image()
        self.assertEqual(fake.read_bytes(self.img, lib["start"] * 512, 24 * 512), boot)

    def test_rewritten_card_keeps_its_library(self) -> None:
        lib = self.library()
        self.assertEqual(self.steps(), ["relocate", "create", "mkfs", "retype", "retire"])
        self.rewrite_image()
        self.assertNotIn("6", self.w.disk("mmcblk1")["parts"])
        self.assertEqual(self.w.disk("mmcblk1")["parts"]["5"]["type"], BASICDATA)
        self.w.run(self.D60, "start")
        self.assertEqual(self.steps(), ["relocate", "create", "retire"])  # no mkfs, no retype
        create = [c for c in self.w.calls() if c["tool"] == "sfdisk" and "-N" in c["args"]]
        self.assertEqual(len(create), 1)
        self.assert_kept(lib)
        self.assert_done()
        self.assert_invariant()
        self.assertIn("re-adopting", self.w.boot_log())
        self.assertIn("mmcblk1p6 re-adopted", self.w.read("dev/kmsg"))
        self.assertEqual(self.w.read("sys/class/block/mmcblk1p6/uevent"), "change\n")
        self.assertFalse((self.w.root / "run/thimsy/boot/firstboot.probe").exists())
        # and nothing more at the next boot
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(self.D60, "start")
        self.assertEqual(self.writes(), [])

    def test_a_kernel_that_refuses_an_adopted_library(self) -> None:
        """The library is kept, and the next boot's kernel has it (CU-FIRST-BOOT-5)."""
        lib = self.library()
        self.rewrite_image()
        self.w.run(self.D60, "start", env={"THIMSY_FAKE_FAIL": "partx"})
        self.assertEqual(self.steps(), ["relocate", "create", "retire"])
        self.assert_kept(lib)
        self.assertEqual(self.w.read("run/thimsy/boot/setup.log"),
                         "The games drive will be ready after a restart.\n")
        self.assertIn("finishing at the next boot", self.w.read("dev/kmsg"))
        self.w.clear_calls()
        self.w.reboot()
        self.assertTrue((self.w.root / "dev/mmcblk1p6").exists())
        self.w.run(self.D60, "start")
        self.assertEqual(self.writes(), [])
        self.assertEqual(self.w.read("run/thimsy/boot/setup.log"), "The games drive is ready.\n")

    def test_rewritten_twice(self) -> None:
        lib = self.library()
        for _ in range(2):
            self.rewrite_image()
            self.w.run(self.D60, "start")
            self.assertNotIn("mkfs", self.steps())
            self.assert_kept(lib)

    def test_power_cut_while_adopting(self) -> None:
        for step, mode in [(s, m) for s in ("relocate", "create", "retire")
                           for m in ("before", "after")]:
            with self.subTest(step=step, mode=mode):
                w = World(Path(tempfile.mkdtemp(prefix="test-rcs-adopt-")))
                self.addCleanup(shutil.rmtree, str(w.tmp), True)
                self.w = w
                w.standard()
                w.cmdline("root=PARTUUID=11111111-0000-4000-8000-000000000003")
                w.mounted_root("179:19")
                self.others = {n: w.disk_bytes(n) for n in ("mmcblk0", "mmcblk2")}
                self.with_bytes(w)
                lib = self.library(w)
                self.rewrite_image(w)
                w.run(self.D60, "start", env={"THIMSY_FAKE_POWERCUT": "%s:%s" % (step, mode)},
                      check=False)
                self.assertTrue((w.root / ".powercut").exists(), "the cut did not happen")
                self.assert_invariant()
                w.reboot()
                w.run(self.D60, "start")
                self.assertNotIn("mkfs", self.steps())
                self.assert_kept(lib, w)
                self.assert_done()
                self.assert_invariant()

    def world(self, prefix: str) -> Path:
        """A fresh world for a subtest, booted from mmcblk1; the card's bytes' path."""
        w = World(Path(tempfile.mkdtemp(prefix=prefix)))
        self.addCleanup(shutil.rmtree, str(w.tmp), True)
        self.w = w
        w.standard()
        w.cmdline("root=PARTUUID=11111111-0000-4000-8000-000000000003")
        w.mounted_root("179:19")
        self.others = {n: w.disk_bytes(n) for n in ("mmcblk0", "mmcblk2")}
        return self.with_bytes(w)

    def test_no_complete_exfat_is_formatted(self) -> None:
        """A second-hand card gets a fresh library: a boot sector without its root directory
        (a cut format), another filesystem, or nothing at all."""
        for case in ("torn", "ntfs", "zeros"):
            with self.subTest(case=case):
                img = self.world("test-rcs-other-")
                off = GAMES_START * 512
                if case == "torn":
                    fake.write_exfat(img, off, 4 * 1024 * MIB * 512, "THIMSY", complete=False)
                elif case == "ntfs":
                    fake.patch_bytes(img, off + 3, b"NTFS    ")
                self.w.run(self.D60, "start")
                self.assertEqual(self.steps(), ["relocate", "create", "mkfs", "retype", "retire"])
                self.assert_done()
                self.assertEqual(fake.sniff_exfat(img, off),
                                 {"type": "exfat", "label": "THIMSY", "complete": True})

    def test_a_renamed_or_small_library_is_adopted(self) -> None:
        """REV4 (linux-host-impls-4): a complete exFAT at the games start is the old library
        whatever its label (the user renamed or cleared it on a PC) or size: adopted, not
        formatted."""
        for case, label, mib, what in (("label OTHER", "OTHER", 4 * 1024, 'an exFAT labelled "OTHER"'),
                                       ("no label", "", 4 * 1024, "an exFAT without a label"),
                                       ("short volume", "THIMSY", 32, "exFAT THIMSY")):
            with self.subTest(case=case):
                img = self.world("test-rcs-renamed-")
                off = GAMES_START * 512
                fake.write_exfat(img, off, mib * MIB * 512, label)
                fake.patch_bytes(img, off + 20 * MIB * 512, self.MARK)
                self.w.run(self.D60, "start")
                self.assertEqual(self.steps(), ["relocate", "create", "retire"])  # no mkfs
                p6 = self.w.disk("mmcblk1")["parts"]["6"]
                self.assertEqual((p6["start"], p6["size"], p6["type"], p6["name"]),
                                 (GAMES_START, mib * MIB, BASICDATA, "games"))
                self.assertEqual(fake.read_bytes(img, off + 20 * MIB * 512, len(self.MARK)), self.MARK)
                self.assertEqual(fake.sniff_exfat(img, off), {"type": "exfat", "label": label, "complete": True})
                self.assertIn(what + " found at sector %d: re-adopting" % GAMES_START, self.w.boot_log())
                if case == "short volume":
                    self.assertIn("under 64 MiB; it is kept", self.w.boot_log())
                self.assert_invariant()
                self.assert_others_untouched()

    def other_library(self, img: Path, kind: str) -> None:
        """The games drive as a PC formats it, with a saved game in it. It fills the installer's
        entry 6, which ends at the card's last usable sector and not on a whole MiB."""
        off, size = GAMES_START * 512, (self.w.disk("mmcblk1")["size_sectors"] - 33 - GAMES_START) * 512
        {"vfat": fake.write_fat32, "ext4": fake.write_ext4}[kind](img, off, size, "MYGAMES")
        fake.patch_bytes(img, off + 300 * MIB * 512, self.MARK)

    def assert_other_kept(self, img: Path, kind: str) -> None:
        self.assertNotIn("mkfs", self.steps())
        p = self.w.disk("mmcblk1")["parts"]
        self.assertEqual((p["6"]["start"], p["6"]["type"], p["6"]["name"]), (GAMES_START, BASICDATA, "games"))
        self.assertEqual(p["5"]["type"], RESERVED)
        self.assertEqual(fake.sniff_fs(img, GAMES_START * 512),
                         {"type": kind, "label": "MYGAMES", "complete": True})
        # The kernel refuses an ext4 with more blocks than its partition has. ext4 counts 4 KiB
        # blocks (s_blocks_count), FAT32 sectors (BPB_TotSec32).
        at, unit = {"ext4": (1024 + 4, 8), "vfat": (32, 1)}[kind]
        length = int.from_bytes(fake.read_bytes(img, GAMES_START * 512 + at, 4), "little") * unit
        self.assertGreaterEqual(p["6"]["size"], length, "the entry is shorter than its filesystem")
        self.assertLessEqual(p["6"]["start"] + p["6"]["size"] - 1, self.w.disk("mmcblk1")["last_lba"])
        self.assertEqual(fake.read_bytes(img, (GAMES_START + 300 * MIB) * 512, len(self.MARK)), self.MARK)
        self.assert_invariant()
        self.assert_others_untouched()

    def test_a_library_on_fat32_or_ext4_is_kept(self) -> None:
        """The player formatted the games drive on a PC (Windows proposes FAT32 up to 32 GB), and
        the image was written again: the library is kept as an exFAT one is."""
        for kind, what in (("vfat", "a FAT"), ("ext4", "an ext4")):
            with self.subTest(kind=kind):
                img = self.world("test-rcs-kept-")
                self.other_library(img, kind)
                self.w.run(self.D60, "start")
                self.assertEqual(self.steps(), ["relocate", "create", "retype", "retire"])
                self.assert_other_kept(img, kind)
                self.assertIn(what + " found at sector %d: keeping it" % GAMES_START, self.w.boot_log())
                self.assertEqual(self.w.read("sys/class/block/mmcblk1p6/uevent"), "change\n")
                self.assertIn("The games drive is ready.", self.w.read("run/thimsy/boot/setup.log"))
                self.assertFalse((self.w.root / "run/thimsy/boot/firstboot.probe").exists())
                self.w.clear_calls()
                self.w.reboot()
                self.w.run(self.D60, "start")
                self.assertEqual(self.writes(), [])

    def test_a_kernel_that_refuses_a_library_on_ext4(self) -> None:
        """It is kept, and the next boot's kernel has it (CU-FIRST-BOOT-5)."""
        self.other_library(self.img, "ext4")
        self.w.run(self.D60, "start", env={"THIMSY_FAKE_FAIL": "partx"})
        self.assertEqual(self.steps(), ["relocate", "create", "retype", "retire"])
        self.assert_other_kept(self.img, "ext4")
        self.assertEqual(self.w.read("run/thimsy/boot/setup.log"),
                         "The games drive will be ready after a restart.\n")
        self.w.clear_calls()
        self.w.reboot()
        self.assertTrue((self.w.root / "dev/mmcblk1p6").exists())
        self.w.run(self.D60, "start")
        self.assertEqual(self.writes(), [])

    def test_a_fat32_library_under_the_installers_reserved_entry_is_kept(self) -> None:
        """An older installer found no exFAT there and left entry 6 Linux reserved over the drive."""
        self.other_library(self.img, "vfat")
        d = self.w.disk("mmcblk1")
        d["last_lba"] = d["size_sectors"] - 34
        d["parts"]["6"] = {"start": GAMES_START, "size": d["last_lba"] + 1 - GAMES_START, "type": RESERVED,
                           "uuid": "66666666-0000-4000-8000-000000000006", "name": "games",
                           "fs": fake.sniff_fs(self.img, GAMES_START * 512)}
        fake.save_disk(self.w.root, d)
        self.w.reboot()
        # Unreadable first: neither formatted nor given out.
        r = self.w.run(self.D60, "start", env={"THIMSY_FAKE_FAIL": "dd"}, check=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(self.writes(), [])
        self.assertIn("entry 6 not formatted, trying again", self.w.boot_log())
        self.w.reboot()
        self.w.run(self.D60, "start")
        self.assertEqual(self.steps(), ["retype", "retire"])
        self.assert_other_kept(self.img, "vfat")

    def test_power_cut_while_keeping_an_ext4_library(self) -> None:
        for cut in ("create:after", "retype:before", "retype:after"):
            with self.subTest(cut=cut):
                img = self.world("test-rcs-keepcut-")
                self.other_library(img, "ext4")
                self.w.run(self.D60, "start", env={"THIMSY_FAKE_POWERCUT": cut}, check=False)
                self.assertTrue((self.w.root / ".powercut").exists(), "the cut did not happen")
                self.w.reboot()
                self.w.run(self.D60, "start")
                self.assert_other_kept(img, "ext4")

    def test_a_backup_superblock_of_an_older_ext4_is_no_library(self) -> None:
        """Another system's ext4 lay over the whole card, and a block group's copy of its
        superblock is where the first one of a filesystem would be."""
        fake.write_ext4(self.img, GAMES_START * 512, 512 * MIB * 512, "STORAGE", group=3)
        self.w.run(self.D60, "start")
        self.assertIn("mkfs", self.steps())
        self.assert_done()

    def test_a_read_error_formats_nothing(self) -> None:
        """REV4 (linux-host-impls-4): when the games start can't be read, no entry is made and
        nothing is formatted; the next boot reads it and adopts the library."""
        lib = self.library()
        self.rewrite_image()
        r = self.w.run(self.D60, "start", env={"THIMSY_FAKE_FAIL": "dd"}, check=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(self.steps(), ["relocate"])  # no create, no mkfs, info kept
        self.assertNotIn("6", self.w.disk("mmcblk1")["parts"])
        self.assertEqual(self.w.disk("mmcblk1")["parts"]["5"]["type"], BASICDATA)
        self.assertIn("could not read mmcblk1 at sector %d" % GAMES_START, self.w.boot_log())
        self.assertNotIn("creating entry 6 failed", self.w.boot_log())
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(self.D60, "start")
        self.assertEqual(self.steps(), ["create", "retire"])
        self.assert_kept(lib)
        self.assert_done()

    def test_library_longer_than_the_card_is_clamped(self) -> None:
        fake.write_exfat(self.img, GAMES_START * 512, 64 * 1024 * MIB * 512, "THIMSY")
        self.w.run(self.D60, "start")
        self.assertEqual(self.steps(), ["relocate", "create", "retire"])
        d = self.w.disk("mmcblk1")
        p6 = d["parts"]["6"]
        self.assertEqual(p6["start"], GAMES_START)
        self.assertEqual(p6["start"] + p6["size"], d["last_lba"] + 1)
        self.assertEqual(p6["type"], BASICDATA)
        self.assertIn("runs past the card", self.w.boot_log())

    def test_library_extent_is_its_volume_length(self) -> None:
        """A library smaller than the free space keeps its own size."""
        fake.write_exfat(self.img, GAMES_START * 512, 4 * 1024 * MIB * 512, "THIMSY")
        self.w.run(self.D60, "start")
        self.assertEqual(self.steps(), ["relocate", "create", "retire"])
        p6 = self.w.disk("mmcblk1")["parts"]["6"]
        self.assertEqual((p6["start"], p6["size"]), (GAMES_START, 4 * 1024 * MIB))
        self.assert_invariant()


@needs_sh
@needs_links
class TestD60PackIns(D60Case):
    """CU-W40-D9b-1: the first boot copies /usr/share/thimsy/pack-ins onto the new exFAT while
    entry 6 is still Linux reserved, and, once it is retyped, writes Nano's box art index naming
    the drive's folder. The fake mount mounts nothing, so the copy lands in the mount point itself.
    The index is in Nano's /data tree, which is the config folder's data (the root's /data is a
    link to it); S00base makes data/system before any deferred script runs."""

    SEED = "run/thimsy/boot/firstboot.seed"
    CONFIG = "storage/.config/thimsy"
    INDEX_DIR = CONFIG + "/data/system/nano_scrape"
    INDEX = INDEX_DIR + "/index.json"
    INDEX_TMP = "storage/.config/.thimsy-nano-index.tmp"
    INDEX_PENDING = "storage/.config/.thimsy-packin-index.pending"

    def setUp(self) -> None:
        super().setUp()
        img = fake.image_path(self.w.root, "mmcblk1")
        if not fake.make_sparse(img, self.w.disk("mmcblk1")["size_sectors"] * 512):
            self.skipTest("this filesystem cannot make sparse files")
        self.pack_ins()

    def pack_ins(self, w: Optional["World"] = None) -> None:
        w = w or self.w
        (w.root / self.CONFIG / "data/system").mkdir(parents=True, exist_ok=True)
        if not os.path.lexists(str(w.root / "data")):
            os.symlink(self.CONFIG + "/data", str(w.root / "data"))  # as 10-android-links.sh makes it
        w.write("usr/share/thimsy/pack-ins/ROMs/nes/New.nes", "NEW")
        w.write("usr/share/thimsy/pack-ins/ROMs/nes/LICENSE.txt", "MIT")
        w.write("usr/share/thimsy/pack-ins/ES-DE/gamelists/nes/gamelist.xml", "<gameList/>")
        w.write("usr/share/thimsy/pack-ins/nano-index.json", json.dumps({"version": 2, "items": [
            {"rom": "@GAMES@/ROMs/nes/New.nes", "box": "@GAMES@/ES-DE/downloaded_media/nes/covers/New.png"}]}))

    def order(self) -> List[str]:
        """mount, umount and the GPT and mkfs writes, in order."""
        out = []
        for c in self.w.calls():
            if c.get("note") == "no power":
                continue
            if c["tool"] in ("mount", "umount") and any(self.SEED in a for a in c["args"]):
                out.append(c["tool"])
            elif c["tool"] in ("sfdisk", "mkfs.exfat") and c["args"][:1] != ["--dump"]:
                out.append("write")
        return out

    def test_first_boot_copies_them(self) -> None:
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assertEqual(self.steps(), ["relocate", "create", "mkfs", "retype", "retire"])
        # Mounted after mkfs and unmounted before the retype: nothing mounts or scans it yet.
        self.assertEqual(self.order(), ["write", "write", "write", "mount", "umount", "write", "write"])
        mount = next(c["args"] for c in self.w.calls() if c["tool"] == "mount")
        self.assertEqual(mount, ["-t", "exfat", "/dev/mmcblk1p6", "/" + self.SEED])
        self.assertEqual(self.w.read(self.SEED + "/ROMs/nes/New.nes"), "NEW")
        self.assertEqual(self.w.read(self.SEED + "/ROMs/nes/LICENSE.txt"), "MIT")
        self.assertEqual(self.w.read(self.SEED + "/ES-DE/gamelists/nes/gamelist.xml"), "<gameList/>")
        # The fake exFAT's serial is 0x1234ABCD: thimsy-session mounts it at /storage/1234-ABCD.
        # Read through the partition's node, which mkfs.exfat wrote through, not the disk's
        # (review of #54: the two nodes have a cache each).
        dd = [c["args"] for c in self.w.calls() if c["tool"] == "dd"]
        mkfs = next(i for i, c in enumerate(self.w.calls()) if c["tool"] == "mkfs.exfat")
        after = [c["args"] for c in self.w.calls()[mkfs:] if c["tool"] == "dd"]
        self.assertEqual([a[0] for a in after], ["if=/dev/mmcblk1p6"], dd)
        self.assertIn("skip=0", after[0])
        self.assertIn("count=1", after[0])
        item, = json.loads(self.w.read(self.INDEX))["items"]
        self.assertEqual(item["rom"], "/storage/1234-ABCD/ROMs/nes/New.nes")
        self.assertEqual(item["box"], "/storage/1234-ABCD/ES-DE/downloaded_media/nes/covers/New.png")
        self.assertEqual(os.stat(str(self.w.root / self.INDEX)).st_mode & 0o777, 0o600)
        self.assertEqual(os.stat(str(self.w.root / self.INDEX)).st_nlink, 1)
        self.assertEqual(os.stat(str(self.w.root / self.INDEX_DIR)).st_mode & 0o777, 0o700)
        # Nano's (uid 1000), which reads and rewrites it: the folder, and the index before it
        # takes its name (review C3: both were root's, 0700 and 0600, so Nano could not open them).
        # Round 2, P5: the folder is named from inside data/system and the index is written in
        # root's /storage/.config, so no path through nano's tree is given to chown or to a write.
        chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
        self.assertEqual(chown, [["-h", "1000:1000", "nano_scrape"],
                                 ["-h", "1000:1000", "/" + self.INDEX_TMP]])
        self.assertFalse((self.w.root / self.INDEX_TMP).exists())
        self.assertFalse((self.w.root / self.INDEX_PENDING).exists())
        self.assertEqual(sorted(os.listdir(str(self.w.root / self.INDEX_DIR))), ["index.json"])
        props = [c["args"] for c in self.w.calls() if c["tool"] == "thimsy-prop"]
        self.assertIn(["set", "sys.gammaos.nano.scrape_reload", "pack-ins-1234-ABCD"], props)
        # Round 2, S2: the index is written after the retype, when this format is the last.
        log = self.w.boot_log()
        self.assertLess(log.index("retyping entry 6 basic data"), log.index("Nano's box art index lists"))

    SETUP_LOG = "run/thimsy/boot/setup.log"

    def test_the_setup_log_lists_the_steps(self) -> None:
        # parity-01: the wizard's "Configuring Thimsy..." page tails these lines, as
        # Android's tails setup.sh's step lines.
        self.w.run(self.D60, "start")
        self.assertEqual(self.w.read(self.SETUP_LOG).splitlines(), [
            "Preparing the games drive.", "Copying the pack-in games.",
            "Listing the pack-in games.", "The games drive is ready."])
        self.assertEqual(os.stat(str(self.w.root / self.SETUP_LOG)).st_mode & 0o777, 0o644)

    def test_a_boot_with_nothing_to_do_writes_only_ready(self) -> None:
        # Entry 6 already basic data, as after a factory reset.
        self.w.run(self.D60, "start")
        self.w.reboot()
        self.w.run(self.D60, "start")
        self.assertEqual(self.w.read(self.SETUP_LOG).splitlines(),
                         ["The games drive is ready."])

    def test_a_mount_failure_still_writes_ready(self) -> None:
        self.w.run(self.D60, "start", env={"THIMSY_FAKE_FAIL": "mount-exfat"})
        lines = self.w.read(self.SETUP_LOG).splitlines()
        self.assertEqual(lines[-1], "The games drive is ready.")
        self.assertNotIn("Listing the pack-in games.", lines)

    READY = "The games drive is ready."

    def test_a_drive_in_use_is_unmounted_again(self) -> None:
        # CU-FIRST-BOOT-20: a program had a file on the new drive open as the copy ended.
        self.w.write(".umount-busy", "2\n")
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assertEqual(self.order(), ["write", "write", "write", "mount", "umount", "umount", "umount",
                                        "write", "write"])
        self.assertEqual(self.w.read(self.SETUP_LOG).splitlines()[-1], self.READY)
        self.assertEqual(self.w.read("sys/class/block/mmcblk1p6/uevent"), "change\n")
        self.assertIn("/storage/1234-ABCD/", self.w.read(self.INDEX))

    def test_a_drive_that_stays_in_use_waits_for_the_next_start(self) -> None:
        self.w.write(".umount-busy", "99\n")
        self.w.run(self.D60, "start", env={"THIMSY_SEED_WAIT_S": "1"})
        self.assert_done()   # finished on the card all the same, with its index
        self.assertIn("/storage/1234-ABCD/", self.w.read(self.INDEX))
        self.assertEqual(self.w.read(self.SETUP_LOG).splitlines()[-1],
                         "The games drive will be ready after a restart.")
        # Not announced: thimsy-session would call its check failed.
        self.assertNotIn("change", self.w.read("sys/class/block/mmcblk1p6/uevent"))
        self.assertIn("still in use", self.w.read("dev/kmsg"))

    def test_no_pack_ins_no_mount(self) -> None:
        shutil.rmtree(str(self.w.root / "usr/share/thimsy/pack-ins"))
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assertNotIn("mount", self.order())
        self.assertFalse((self.w.root / self.INDEX).exists())

    def test_an_index_with_games_is_kept(self) -> None:
        mine = json.dumps({"version": 2, "items": [{"rom": "/storage/emulated/0/ROMs/gb/Mine.gb"}]})
        self.w.write(self.INDEX, mine)
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assertEqual(self.w.read(self.INDEX), mine)
        self.assertEqual(self.w.read(self.SEED + "/ROMs/nes/New.nes"), "NEW")
        self.assertNotIn("set", [a for c in self.w.calls() if c["tool"] == "thimsy-prop" for a in c["args"]])

    def test_an_empty_index_is_replaced(self) -> None:
        self.w.write(self.INDEX, '{\n  "version": 2,\n  "items": []\n}\n')
        self.w.run(self.D60, "start")
        self.assertIn("/storage/1234-ABCD/", self.w.read(self.INDEX))

    def planted(self, name: str) -> Path:
        """NAME in the config folder (data, data/system or the index folder) is a link to a
        folder elsewhere that has what the tree would have under that name."""
        elsewhere = self.w.root / "elsewhere"
        rest = (self.INDEX_DIR[len(self.CONFIG) + 1:] + "/")[len(name) + 1:]
        (elsewhere / rest).mkdir(parents=True)
        at = self.w.root / self.CONFIG / name
        if at.is_dir():
            shutil.rmtree(str(at))
        os.symlink(str(elsewhere), str(at))
        return elsewhere

    def assert_nothing_through(self, elsewhere: Path, said: str) -> None:
        self.assert_done()
        self.assertEqual([str(p.relative_to(elsewhere)) for p in elsewhere.rglob("*") if not p.is_dir()], [])
        self.assertFalse([c for c in self.w.calls() if c["tool"] == "chown"])
        self.assertFalse((self.w.root / self.INDEX_TMP).exists())
        self.assertIn(said, self.w.read("dev/kmsg"))
        self.assertNotIn("set", [a for c in self.w.calls() if c["tool"] == "thimsy-prop" for a in c["args"]])
        # The drive is made and has its games all the same.
        self.assertEqual(self.w.read(self.SEED + "/ROMs/nes/New.nes"), "NEW")

    def test_an_index_folder_that_is_a_link_is_not_written_through(self) -> None:
        # /data/system is nano's: root neither writes nor changes owners through a link there.
        elsewhere = self.planted("data/system/nano_scrape")
        self.w.run(self.D60, "start")
        self.assert_nothing_through(elsewhere, "/data/system/nano_scrape is a link")

    def test_a_link_on_the_way_to_the_index_folder_is_not_written_through(self) -> None:
        # Round 2, P5: data and data/system are nano's too. With a link there, the old
        # "mkdir -p", "chmod" and the redirection went where the link named, as root.
        for name in ("data/system", "data"):
            with self.subTest(name=name):
                self.setUp()
                elsewhere = self.planted(name)
                self.w.run(self.D60, "start")
                self.assert_nothing_through(elsewhere, "/data/system is behind a link")

    def test_an_index_that_is_a_link_is_replaced_not_followed(self) -> None:
        # The name is nano's: what a link there names is neither read nor written.
        for kind in ("file", "folder", "nothing"):
            with self.subTest(kind=kind):
                self.setUp()
                elsewhere = self.w.root / "elsewhere"
                elsewhere.mkdir()
                target = elsewhere / "target"
                if kind == "file":
                    target.write_text("keep")
                elif kind == "folder":
                    target.mkdir()
                (self.w.root / self.INDEX_DIR).mkdir()
                os.symlink(str(target), str(self.w.root / self.INDEX))
                self.w.run(self.D60, "start")
                self.assert_done()
                self.assertFalse(os.path.islink(str(self.w.root / self.INDEX)))
                self.assertIn("/storage/1234-ABCD/", self.w.read(self.INDEX))
                if kind == "file":
                    self.assertEqual(target.read_text(), "keep")
                elif kind == "folder":
                    self.assertEqual(os.listdir(str(target)), [])
                else:
                    self.assertFalse(target.exists())
                self.assertFalse((self.w.root / self.INDEX_TMP).exists())

    def test_an_existing_index_folder_keeps_its_mode(self) -> None:
        # Nano's folder: no chmod and no chown of a folder that is there (round 2, P5).
        (self.w.root / self.INDEX_DIR).mkdir()
        os.chmod(str(self.w.root / self.INDEX_DIR), 0o750)
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assertEqual(os.stat(str(self.w.root / self.INDEX_DIR)).st_mode & 0o777, 0o750)
        chown = [c["args"] for c in self.w.calls() if c["tool"] == "chown"]
        self.assertEqual(chown, [["-h", "1000:1000", "/" + self.INDEX_TMP]])
        self.assertIn("/storage/1234-ABCD/", self.w.read(self.INDEX))

    def test_no_data_tree_no_index(self) -> None:
        shutil.rmtree(str(self.w.root / self.CONFIG / "data"))
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assertFalse((self.w.root / self.CONFIG / "data").exists())
        self.assertIn("Nano's box art index is not written", self.w.read("dev/kmsg"))

    def test_a_mount_failure_still_makes_the_drive(self) -> None:
        self.w.run(self.D60, "start", env={"THIMSY_FAKE_FAIL": "mount-exfat"})
        self.assert_done()
        self.assertFalse((self.w.root / self.INDEX).exists())
        self.assertIn("could not mount mmcblk1p6", self.w.read("dev/kmsg"))

    def test_an_adopted_library_gets_nothing(self) -> None:
        """A re-written card keeps its library as it is (device-safety-2): no copy."""
        self.w.run(self.D60, "start")
        TestD60Readopt.rewrite_image(self)
        shutil.rmtree(str(self.w.root / self.INDEX_DIR))
        self.w.run(self.D60, "start")
        self.assertNotIn("mount", self.order())
        self.assertFalse((self.w.root / self.INDEX).exists())

    def test_power_cut_copies_again(self) -> None:
        """A cut after mkfs, during the copy or before the retype leaves entry 6 reserved: the
        next boot formats it and copies the games again. The second format has a new serial
        (the fake's second is 1235-ABCE), and the index names that one (round 2, S2: written
        before the retype, the first format's index was kept as "Nano's own")."""
        self.assertEqual([fake.exfat_serial_name(n) for n in (0, 1)], ["1234-ABCD", "1235-ABCE"])
        for step, mode in (("mkfs", "after"), ("retype", "before")):
            with self.subTest(step=step, mode=mode):
                w = World(Path(tempfile.mkdtemp(prefix="test-rcs-cut-")))
                self.addCleanup(shutil.rmtree, str(w.tmp), True)
                self.w = w
                w.standard()
                w.cmdline("root=PARTUUID=11111111-0000-4000-8000-000000000003")
                w.mounted_root("179:19")
                fake.make_sparse(fake.image_path(w.root, "mmcblk1"), w.disk("mmcblk1")["size_sectors"] * 512)
                self.others = {n: w.disk_bytes(n) for n in ("mmcblk0", "mmcblk2")}
                self.pack_ins(w)
                w.run(self.D60, "start", env={"THIMSY_FAKE_POWERCUT": "%s:%s" % (step, mode)}, check=False)
                self.assertTrue((w.root / ".powercut").exists(), "the cut did not happen")
                self.assertEqual(w.disk("mmcblk1")["parts"]["6"]["type"], RESERVED)
                self.assertFalse((w.root / self.INDEX).exists(), "an index for a format that is not the last")
                if step == "retype":  # the marker is written and synced before the retype
                    self.assertEqual(w.read(self.INDEX_PENDING).strip(), "1234-ABCD")
                w.reboot()
                w.run(self.D60, "start")
                self.assert_done()
                self.assertEqual(w.read(self.SEED + "/ROMs/nes/New.nes"), "NEW")
                index = w.read(self.INDEX)
                self.assertIn("/storage/1235-ABCE/", index)
                self.assertNotIn("1234-ABCD", index)
                # The first format's marker was replaced by the second's, and that one is spent.
                self.assertFalse((w.root / self.INDEX_PENDING).exists())
                props = [c["args"] for c in w.calls() if c["tool"] == "thimsy-prop"]
                self.assertIn(["set", "sys.gammaos.nano.scrape_reload", "pack-ins-1235-ABCE"], props)

    def test_power_cut_after_the_retype_leaves_no_wrong_index(self) -> None:
        """A cut once the retype is on the card: the drive is ready with its games, and the next
        boot formats nothing but writes the owed index (CU-W40-D9b-2: the marker written
        before the retype names the serial), then drops the marker."""
        self.w.run(self.D60, "start", env={"THIMSY_FAKE_POWERCUT": "retype:after"}, check=False)
        self.assertTrue((self.w.root / ".powercut").exists(), "the cut did not happen")
        self.assertEqual(self.w.disk("mmcblk1")["parts"]["6"]["type"], BASICDATA)
        self.w.reboot()
        self.w.clear_calls()
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assertNotIn("mkfs", self.steps())
        self.assertIn("/storage/1234-ABCD/", self.w.read(self.INDEX))
        self.assertFalse((self.w.root / self.INDEX_PENDING).exists())
        props = [c["args"] for c in self.w.calls() if c["tool"] == "thimsy-prop"]
        self.assertIn(["set", "sys.gammaos.nano.scrape_reload", "pack-ins-1234-ABCD"], props)

    def cut_after_the_retype(self) -> None:
        self.w.run(self.D60, "start", env={"THIMSY_FAKE_POWERCUT": "retype:after"}, check=False)
        self.assertTrue((self.w.root / ".powercut").exists(), "the cut did not happen")
        self.assertTrue((self.w.root / self.INDEX_PENDING).exists(), "no marker was left")
        self.w.reboot()

    def test_the_marker_is_kept_when_the_serial_cannot_be_read(self) -> None:
        """A boot that cannot read the drive's serial has not shown the marker names another
        drive: it is kept, and the next boot writes the owed index."""
        self.cut_after_the_retype()
        self.w.run(self.D60, "start", env={"THIMSY_FAKE_FAIL": "dd"}, check=False)
        self.assertTrue((self.w.root / self.INDEX_PENDING).exists())
        self.assertFalse((self.w.root / self.INDEX).exists())
        self.w.reboot()
        self.w.run(self.D60, "start")
        self.assertIn("/storage/1234-ABCD/", self.w.read(self.INDEX))
        self.assertFalse((self.w.root / self.INDEX_PENDING).exists())

    def test_a_marker_without_its_newline_still_names_the_drive(self) -> None:
        self.cut_after_the_retype()
        marker = self.w.root / self.INDEX_PENDING
        marker.write_text(marker.read_text().rstrip("\n"))
        self.w.run(self.D60, "start")
        self.assertIn("/storage/1234-ABCD/", self.w.read(self.INDEX))
        self.assertFalse(marker.exists())

    def test_a_failed_index_write_is_tried_again_at_the_next_boot(self) -> None:
        """seed_index refused (the index folder a link) after the retype: the marker stays,
        and once the link is gone the next boot writes the index."""
        elsewhere = self.planted("data/system/nano_scrape")
        self.w.run(self.D60, "start")
        self.assert_nothing_through(elsewhere, "/data/system/nano_scrape is a link")
        self.assertTrue((self.w.root / self.INDEX_PENDING).exists())
        os.unlink(str(self.w.root / self.INDEX_DIR))
        self.w.reboot()
        self.w.run(self.D60, "start")
        self.assertIn("/storage/1234-ABCD/", self.w.read(self.INDEX))
        self.assertFalse((self.w.root / self.INDEX_PENDING).exists())

    def test_a_marker_for_another_drive_or_no_drive_is_dropped(self) -> None:
        self.w.run(self.D60, "start")
        self.assert_done()
        os.unlink(str(self.w.root / self.INDEX))
        for marker in ("9999-9999\n", "junk\n"):
            with self.subTest(marker=marker):
                self.w.write(self.INDEX_PENDING, marker)
                self.w.reboot()
                self.w.run(self.D60, "start")
                self.assertFalse((self.w.root / self.INDEX_PENDING).exists())
                self.assertFalse((self.w.root / self.INDEX).exists())

    def test_a_marker_that_is_not_a_file_is_dropped(self) -> None:
        """A link or a FIFO at the marker's name would stop the next marker's write (or hang its
        read): it is removed, what a link names is left alone, and no index is written."""
        self.w.run(self.D60, "start")
        self.assert_done()
        os.unlink(str(self.w.root / self.INDEX))
        marker = str(self.w.root / self.INDEX_PENDING)
        target = self.w.root / "elsewhere"
        target.write_text("1234-ABCD\n")
        for kind in ("link", "fifo"):
            with self.subTest(kind=kind):
                if kind == "link":
                    os.symlink(str(target), marker)
                else:
                    os.mkfifo(marker)
                self.w.reboot()
                before = self.w.read("dev/kmsg").count("not a regular file")
                self.w.run(self.D60, "start")
                self.assertFalse(os.path.lexists(marker))
                self.assertFalse((self.w.root / self.INDEX).exists())
                self.assertEqual(self.w.read("dev/kmsg").count("not a regular file"), before + 1)
                self.assertEqual(target.read_text(), "1234-ABCD\n")

    def test_a_marker_left_after_the_index_was_written_changes_nothing(self) -> None:
        """A cut between the index's write and the marker's removal (CU-W40-D9b-2): the marker names
        this drive, but the index already lists games, maybe Nano's own by now. It is kept as it is,
        nothing asks Nano to read it again, and the marker goes."""
        self.w.run(self.D60, "start")
        self.assert_done()
        mine = json.dumps({"version": 2, "items": [{"rom": "/storage/1234-ABCD/ROMs/gb/Mine.gb"}]})
        self.w.write(self.INDEX, mine)
        self.w.write(self.INDEX_PENDING, "1234-ABCD\n")
        self.w.reboot()
        self.w.clear_calls()
        self.w.run(self.D60, "start")
        self.assertEqual(self.w.read(self.INDEX), mine)
        self.assertFalse((self.w.root / self.INDEX_PENDING).exists())
        self.assertNotIn("set", [a for c in self.w.calls() if c["tool"] == "thimsy-prop" for a in c["args"]])


@needs_sh
@needs_links
class TestD60Bundle(D60Case):
    """CU-PROGRAMS: the first start of a system whose programs are files on the games drive
    (docs/programs.md 2 and 5). The bundle, a header and a tar archive, lies in the disk's bytes
    where card-layout says. As with the pack-ins, the fake mount mounts nothing: the copies land
    in the mount point. tar, sha256sum and dd are the host's own."""

    SEED = TestD60PackIns.SEED
    CONFIG = TestD60PackIns.CONFIG
    INDEX = TestD60PackIns.INDEX
    SETUP_LOG = TestD60PackIns.SETUP_LOG
    START = GAMES_START + 400 * MIB
    GOOD = {"ppsspp/ppsspp-0123456789ab.img": b"P" * 5000000,
            "retroarch/cores/core-fceumm-0123456789ab.img": b"C" * 70000}
    GAME = b"NEW"

    def setUp(self) -> None:
        super().setUp()
        self.prepare(self.w)

    def prepare(self, w: "World", ident: Optional[str] = None, copy: int = 300 * 1024 * 1024) -> None:
        self.img = fake.image_path(w.root, "mmcblk1")
        if not fake.make_sparse(self.img, w.disk("mmcblk1")["size_sectors"] * 512):
            self.skipTest("this filesystem cannot make sparse files")
        TestD60PackIns.pack_ins(self, w)   # type: ignore[arg-type]
        shutil.rmtree(str(w.root / "usr/share/thimsy/pack-ins/ROMs"))   # they are in the bundle
        shutil.rmtree(str(w.root / "usr/share/thimsy/pack-ins/ES-DE"))
        out = io.BytesIO()
        with tarfile.open(fileobj=out, mode="w", format=tarfile.USTAR_FORMAT) as t:
            files = {"Linux/opt/" + k: v for k, v in self.GOOD.items()}
            files.update({"ROMs/nes/New.nes": self.GAME, "ES-DE/gamelists/nes/gamelist.xml": b"<gameList/>"})
            seen = set()
            for name, data in files.items():
                for d in reversed([str(x) for x in PurePosixPath(name).parents][:-1]):
                    if d not in seen:
                        seen.add(d)
                        ti = tarfile.TarInfo(d)
                        ti.type, ti.mode = tarfile.DIRTYPE, 0o755
                        t.addfile(ti)
                ti = tarfile.TarInfo(name)
                ti.size, ti.mode = len(data), 0o644
                t.addfile(ti, io.BytesIO(data))
        text = out.getvalue()
        text += bytes(-len(text) % (1024 * 1024))
        self.ident = hashlib.sha256(text).hexdigest()
        self.at = self.START * 512
        fake.patch_bytes(self.img, self.at, b"THIMSYBUNDLE1\nid=" + self.ident.encode() + b"\n")
        fake.patch_bytes(self.img, self.at + 1024 * 1024, text)
        w.write("usr/share/thimsy/programs.json", "{}\n")
        w.write("usr/share/thimsy/programs.sha256", "".join(
            "%s  %s\n" % (hashlib.sha256(v).hexdigest(), k) for k, v in self.GOOD.items()))
        w.write("usr/share/thimsy/card-layout",
                "layout=rk3566-1\nbundle.start=%d\nbundle.size=%d\nbundle.copy=%d\nbundle.id=%s\n"
                % (self.START, len(text) + 1024 * 1024, copy, ident or self.ident))

    def order(self) -> List[str]:
        """mount, umount, mkfs and the GPT writes from the format on."""
        return TestD60PackIns.order(self)   # type: ignore[arg-type]

    def on_drive(self, rel: str) -> Optional[bytes]:
        p = self.w.root / self.SEED / rel
        return p.read_bytes() if p.is_file() else None

    def assert_copied(self) -> None:
        for name, data in self.GOOD.items():
            self.assertEqual(self.on_drive("Linux/opt/" + name), data, name)
        self.assertEqual(self.on_drive("ROMs/nes/New.nes"), self.GAME)
        self.assertEqual(self.on_drive("ES-DE/gamelists/nes/gamelist.xml"), b"<gameList/>")

    def tool(self, name: str, text: str) -> None:
        """name replaced: text runs first, then the tool (the fake's, or the host's)."""
        old = self.w.bin / name
        if old.exists():
            os.rename(str(old), str(self.w.bin / (name + ".was")))
            run = 'exec "%s" "$@"' % posix(self.w.bin / (name + ".was"))
        else:
            run = 'exec %s "$@"' % name
        write_lf(old, '#!/bin/sh\nR=$THIMSY_ROOT\n%s\n%s\n' % (text, run))
        os.chmod(str(old), 0o755)

    def test_the_first_start_copies_them(self) -> None:
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assert_copied()
        self.assertEqual(self.steps(), ["relocate", "create", "mkfs", "retype", "retire"])
        # Mounted twice: what is compared comes from the card. Gone before the retype.
        self.assertEqual(self.order(), ["write"] * 3 + ["mount", "umount"] * 2 + ["write"] * 2)
        lines = self.w.read(self.SETUP_LOG).splitlines()
        self.assertEqual([x for x in lines if not x.endswith(" %")], [
            "Preparing the games drive.", "Copying the programs and games.",
            "Listing the pack-in games.", "The games drive is ready."])
        self.assertEqual([x for x in lines if x.endswith(" %")],
                         ["%d %%" % n for n in range(10, 100, 10)])
        self.assertIn("/storage/1234-ABCD/", self.w.read(self.INDEX))
        for left in ("firstboot.read", "firstboot.stop", "firstboot.lock", "firstboot.probe"):
            self.assertFalse((self.w.root / "run/thimsy/boot" / left).exists(), left)

    def low(self, setup: str, menu: str) -> bool:
        """Whether a first start copies through thimsy-readahead, which lowers it, with these of Nano's keys."""
        write_lf(self.w.bin / "thimsy-readahead", '#!/bin/sh\necho "$1 $2 ${3##*/}" >> "$THIMSY_ROOT/low.log"\n'
                                                  # The image's tar (BusyBox) reads the archive's padding too, the host's
                                                  # may not, and then the copy is not whole.
                                                  'shift 2\n"$@"\nrc=$?\ncat > /dev/null\nexit "$rc"\n')
        os.chmod(str(self.w.bin / "thimsy-readahead"), 0o755)
        self.w.write("run/thimsy/props/sys.gammaos.nano.setup_active", setup)
        self.w.write("run/thimsy/props/sys.thimsy.nano.menu_shown", menu)
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assert_copied()
        log = self.w.root / "low.log"
        if not log.exists():
            return False
        self.assertEqual(log.read_text(encoding="utf-8"), "--run - tar\n")
        return True

    def test_the_copy_gives_way_to_nothing_during_setup(self) -> None:
        """CU-SETUP-WORK-2: the wizard waits for it."""
        self.assertFalse(self.low("1", "1"))

    def test_the_copy_gives_way_again_when_setup_ends_first(self) -> None:
        """The wizard goes on after 300 s: from the next piece on the reading, which tar waits for, is lowered."""
        d60 = self.w.root / self.D60
        text = d60.read_text(encoding="utf-8")
        self.assertEqual(text.count("COPY_PIECE_MIB=8\n"), 1)
        write_lf(d60, text.replace("COPY_PIECE_MIB=8\n", "COPY_PIECE_MIB=1\n"))
        # During the first piece; and it reads the archive's padding (as in low()).
        self.tool("tar", 'printf 0 > "$R/run/thimsy/props/sys.gammaos.nano.setup_active"\n'
                         'tar "$@"\nrc=$?\ncat > /dev/null\nexit "$rc"')
        write_lf(self.w.bin / "thimsy-readahead", '#!/bin/sh\necho "$1 $2 ${3##*/}" >> "$THIMSY_ROOT/low.log"\n'
                                                  'shift 2\nexec "$@"\n')
        os.chmod(str(self.w.bin / "thimsy-readahead"), 0o755)
        self.w.write("run/thimsy/props/sys.gammaos.nano.setup_active", "1")
        self.w.write("run/thimsy/props/sys.thimsy.nano.menu_shown", "1")
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assert_copied()
        self.assertEqual(set(self.w.read("low.log").splitlines()), {"--run - dd"})

    def test_a_fifo_as_the_wizards_key_does_not_hold_the_copy(self) -> None:
        """Nano's user may put one there (CU-REVIEW-47): it reads as no wizard."""
        if not hasattr(os, "mkfifo"):
            self.skipTest("no FIFOs here")
        (self.w.root / "run/thimsy/props").mkdir(parents=True, exist_ok=True)
        os.mkfifo(str(self.w.root / "run/thimsy/props/sys.gammaos.nano.setup_active"))
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assert_copied()

    def test_the_copy_gives_way_before_the_menu_shows(self) -> None:
        self.assertTrue(self.low("1", "0"))

    def test_the_copy_gives_way_without_the_wizard(self) -> None:
        self.assertTrue(self.low("0", "1"))

    def test_the_second_start_copies_nothing(self) -> None:
        self.w.run(self.D60, "start")
        self.w.clear_calls()
        self.w.reboot()
        self.w.run(self.D60, "start")
        self.assertEqual(self.order(), [])

    def test_a_system_without_the_list_copies_its_own_pack_ins(self) -> None:
        os.unlink(str(self.w.root / "usr/share/thimsy/programs.json"))
        self.w.write("usr/share/thimsy/pack-ins/ROMs/nes/New.nes", "OLD WAY")
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assertEqual(self.on_drive("ROMs/nes/New.nes"), b"OLD WAY")
        self.assertFalse((self.w.root / self.SEED / "Linux").exists())

    def test_a_bundle_of_another_system_is_not_touched(self) -> None:
        self.prepare(self.w, ident="f" * 64)
        self.w.run(self.D60, "start")
        self.assert_done()   # the drive is used all the same
        self.assertNotIn("mount", self.order())
        self.assertIn("no programs for this system", self.w.read("dev/kmsg"))
        self.assertEqual(self.w.read(self.SETUP_LOG).splitlines(),
                         ["Preparing the games drive.", "The games drive is ready."])
        self.assertFalse((self.w.root / self.INDEX).exists())

    def test_no_bundle_and_no_layout(self) -> None:
        for layout in (None, "layout=rk3566-1\n", "bundle.start=x\nbundle.size=1\nbundle.copy=1\n",
                       "bundle.start=2048\nbundle.copy=1\n"):
            with self.subTest(layout=layout):
                w = self.w
                if layout is None:
                    os.unlink(str(w.root / "usr/share/thimsy/card-layout"))
                else:
                    w.write("usr/share/thimsy/card-layout", layout)
                w.run(self.D60, "start")
                self.assert_done()
                self.assertNotIn("mount", self.order())
                d = w.disk("mmcblk1")   # as a new card again
                d["parts"].pop("6")
                d["parts"]["5"]["type"] = BASICDATA
                fake.save_disk(w.root, d)
                fake.patch_bytes(self.img, GAMES_START * 512, bytes(4096))
                w.reboot()

    def test_copies_that_would_reach_the_bundle(self) -> None:
        # The games start, the new drive's heap and the copies: over the bundle by a little.
        self.prepare(self.w, copy=400 * 1024 * 1024)
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assertNotIn("mount", self.order())
        self.assertIn("in the way of their copies", self.w.read("dev/kmsg"))

    def test_a_copy_that_is_not_whole_is_made_once_more(self) -> None:
        # The first time the card gives something else back.
        self.tool("sha256sum", '[ -e "$R/.once" ] || { : > "$R/.once"; exit 1; }')
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assert_copied()
        # On a new exFAT: over the old copies the new ones would lie behind them, up to the bundle.
        self.assertEqual(self.steps(), ["relocate", "create", "mkfs", "mkfs", "retype", "retire"])
        self.assertEqual(self.w.read(self.SETUP_LOG).count("Copying the programs and games.\n"), 2)
        # The new format's serial.
        self.assertIn("/storage/%s/" % fake.exfat_serial_name(1), self.w.read(self.INDEX))

    def test_a_program_that_stays_wrong_is_deleted(self) -> None:
        bad, good = self.GOOD
        sums = self.w.read("usr/share/thimsy/programs.sha256").splitlines()
        self.w.write("usr/share/thimsy/programs.sha256", "0" * 64 + sums[0][64:] + "\n" + sums[1] + "\n")
        self.w.run(self.D60, "start")
        self.assert_done()   # Nano says which program is missing; the drive is used
        self.assertIsNone(self.on_drive("Linux/opt/" + bad))
        self.assertEqual(self.on_drive("Linux/opt/" + good), self.GOOD[good])
        self.assertEqual(self.steps(), ["relocate", "create", "mkfs", "mkfs", "retype", "retire"])
        self.assertIn("is used without all of the programs", self.w.read("dev/kmsg"))

    def test_a_tar_that_fails(self) -> None:
        self.tool("tar", "cat > /dev/null; exit 1")
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assertEqual(self.steps().count("mkfs"), 2)
        self.assertFalse((self.w.root / self.INDEX).exists())

    def test_a_mount_that_fails(self) -> None:
        self.w.run(self.D60, "start", env={"THIMSY_FAKE_FAIL": "mount-exfat"})
        self.assert_done()
        self.assertEqual(self.w.read(self.SETUP_LOG).splitlines()[-1], "The games drive is ready.")

    def test_a_power_cut_at_each_step(self) -> None:
        cut = ': > "$R/.powercut"; exit 1'
        for where in ("mkfs:before", "mkfs:torn", "mkfs:after", "copy", "sync", "check", "retype:before",
                      "retype:after"):
            with self.subTest(where=where), tempfile.TemporaryDirectory() as tmp:
                self.w = World(Path(tmp))
                self.w.standard()
                self.w.cmdline("root=PARTUUID=11111111-0000-4000-8000-000000000003")
                self.w.mounted_root("179:19")
                self.others = {n: self.w.disk_bytes(n) for n in ("mmcblk0", "mmcblk2")}
                self.prepare(self.w)
                env = {}
                if where == "copy":
                    self.tool("tar", "head -c 3000000 > /dev/null; " + cut)
                elif where == "check":
                    self.tool("sha256sum", cut)
                elif where == "sync":
                    self.tool("sync", '[ ! -d "$R/%s/ROMs" ] || { %s; }' % (self.SEED, cut))
                else:
                    env["THIMSY_FAKE_POWERCUT"] = where
                self.w.run(self.D60, "start", env=env, check=False)
                self.assertTrue((self.w.root / ".powercut").exists())
                self.assert_invariant()
                if where != "retype:after":
                    self.assertNotEqual(self.w.disk("mmcblk1")["parts"]["6"]["type"], BASICDATA)
                for name in ("tar", "sha256sum", "sync"):
                    was = self.w.bin / (name + ".was")
                    if was.exists():
                        os.replace(str(was), str(self.w.bin / name))
                    elif name == "tar" and (self.w.bin / name).exists():
                        os.unlink(str(self.w.bin / name))
                if where != "retype:after":
                    shutil.rmtree(str(self.w.root / self.SEED), ignore_errors=True)
                self.w.clear_calls()
                self.w.reboot()
                self.w.run(self.D60, "start")
                self.assert_done()
                self.assertEqual("mount" in self.order(), where != "retype:after")
                if where != "retype:after":
                    self.assert_copied()
                # The bundle was only read.
                self.assertEqual(fake.read_bytes(self.img, self.at, 13), b"THIMSYBUNDLE1")
                self.assertIn("/storage/", self.w.read(self.INDEX))

    def test_switched_off_while_it_copies(self) -> None:
        # rcK calls "stop" and waits for the lock, 10 s at most.
        self.tool("tar", ': > "$R/.copying"; while [ ! -e "$R/run/thimsy/boot/firstboot.stop" ]; do sleep 0.05; done')
        p = self.w.popen(self.D60, "start")
        until = time.monotonic() + 60
        while not (self.w.root / ".copying").exists() and time.monotonic() < until:
            time.sleep(0.05)
        self.w.run(self.D60, "stop")
        p.communicate(timeout=20)
        self.assertEqual(p.returncode, 1)
        self.assertEqual(self.w.disk("mmcblk1")["parts"]["6"]["type"], RESERVED)
        self.assertFalse((self.w.root / "run/thimsy/boot/firstboot.lock").exists())
        self.assertEqual(self.steps(), ["relocate", "create", "mkfs"])   # not once more
        self.assertIn("starts again at the next boot", self.w.read("dev/kmsg"))
        os.unlink(str(self.w.bin / "tar"))
        self.w.reboot()
        self.w.run(self.D60, "start")
        self.assert_done()
        self.assert_copied()

    def test_a_shutdown_ends_the_copy(self) -> None:
        """The real rcK beside the real D60: the copy ends on "stop" alone, and rcK is what says it."""
        self.tool("tar", ': > "$R/.copying"; while [ ! -e "$R/run/thimsy/boot/firstboot.stop" ]; do sleep 0.05; done')
        p = self.w.popen(self.D60, "start")
        try:
            until = time.monotonic() + 60
            while not (self.w.root / ".copying").exists() and time.monotonic() < until:
                time.sleep(0.05)
            self.w.run(INITD + "/rcK")
            # rcK went on because the copy had ended, not because its ten seconds were over.
            self.assertFalse((self.w.root / "run/thimsy/boot/firstboot.lock").exists())
            p.communicate(timeout=20)
        finally:
            if p.poll() is None:
                self.w.run(self.D60, "stop")
                p.communicate(timeout=60)
        self.assertEqual(p.returncode, 1)
        self.assertEqual(self.w.disk("mmcblk1")["parts"]["6"]["type"], RESERVED)
        self.assertIn("starts again at the next boot", self.w.read("dev/kmsg"))

    def test_stop_with_nothing_running(self) -> None:
        self.w.run(self.D60, "stop")
        self.assertFalse((self.w.root / "run/thimsy/boot/firstboot.stop").exists())

    def test_an_old_library_is_kept_and_nothing_copied(self) -> None:
        size = 9 * 1024 * MIB
        fake.write_exfat(self.img, GAMES_START * 512, size * 512, "MY GAMES")
        mark = b"a saved game"
        fake.patch_bytes(self.img, (GAMES_START + 300 * MIB) * 512, mark)
        self.w.run(self.D60, "start")
        self.assertEqual(self.steps(), ["relocate", "create", "retire"])
        self.assertNotIn("mount", self.order())
        self.assertEqual(self.w.disk("mmcblk1")["parts"]["6"]["type"], BASICDATA)
        self.assertEqual(fake.read_bytes(self.img, (GAMES_START + 300 * MIB) * 512, len(mark)), mark)

    def test_a_fat_library_is_kept_and_nothing_copied(self) -> None:
        fake.write_fat32(self.img, GAMES_START * 512, 9 * 1024 * MIB * 512, "MINE")
        self.w.run(self.D60, "start")
        self.assertEqual(self.steps(), ["relocate", "create", "retype", "retire"])
        self.assertNotIn("mount", self.order())


@needs_sh
class TestD60Guids(D60Case):
    """OA-9: a card written from the image (Etcher, dd) carries the image's pinned, name-based
    GPT GUIDs, the same on every card written from it. D60 replaces them with the kernel's
    random ones on the boot disk only, before anything else is written; a second card written
    from the same image keeps its own until it boots."""

    PINNED_DISK = "5eed0000-0000-5000-8000-000000000000"

    def pin(self, w: "World") -> None:
        for name in ("mmcblk1", "mmcblk2"):
            d = w.disk(name)
            d["parts"] = image_parts("11111111", pinned=True)
            d["disk_id"] = self.PINNED_DISK
            fake.save_disk(w.root, d)
        w.reboot()
        w.cmdline("root=PARTUUID=11111111-0000-5000-8000-000000000003")
        self.others = {n: w.disk_bytes(n) for n in ("mmcblk0", "mmcblk2")}

    def setUp(self) -> None:
        super().setUp()
        self.pin(self.w)

    def guids(self) -> List[str]:
        d = self.w.disk("mmcblk1")
        return [d["disk_id"]] + [d["parts"][k]["uuid"] for k in "12345"]

    def assert_random(self) -> None:
        got = self.guids()
        for g in got:
            self.assertEqual(uuid.UUID(g).version, 4, got)
        self.assertEqual(len(set(got)), len(got), "a GUID is used twice: %r" % got)
        self.assertNotIn(self.PINNED_DISK, got)

    def test_pinned_guids_made_random_first(self) -> None:
        self.w.run(self.D60, "start")
        self.assertEqual(self.steps(), ["guid"] * 6 + ["relocate", "create", "mkfs", "retype",
                                                        "retire"])
        self.assertEqual(self.writes()[0][:2], ["--disk-id", "/dev/mmcblk1"])
        self.assertEqual([a[2] for a in self.writes()[1:6]], ["1", "2", "3", "4", "5"])
        self.assert_random()
        self.assert_done()
        self.assert_others_untouched()   # the clone in slot 2 keeps the image's GUIDs
        self.assertIn("GPT GUIDs of mmcblk1 are random now", self.w.read("dev/kmsg"))
        # The kernel lists the new PARTUUIDs from the next boot; U-Boot reads entry 3's
        # GUID on every boot, so root=PARTUUID= follows it.
        ue = self.w.read("sys/class/block/mmcblk1p3/uevent")
        self.assertIn("PARTUUID=11111111-0000-5000-8000-000000000003", ue)
        self.w.clear_calls()
        self.w.reboot()
        self.assertIn("PARTUUID=%s" % self.w.disk("mmcblk1")["parts"]["3"]["uuid"].lower(),
                      self.w.read("sys/class/block/mmcblk1p3/uevent"))
        self.w.run(self.D60, "start")
        self.assertEqual(self.writes(), [])   # never again, updates included

    def test_power_cut_while_making_them_random(self) -> None:
        for mode in ("before", "after"):
            with self.subTest(mode=mode):
                w = World(Path(tempfile.mkdtemp(prefix="test-rcs-guid-")))
                self.addCleanup(shutil.rmtree, str(w.tmp), True)
                self.w = w
                w.standard()
                w.mounted_root("179:19")
                self.pin(w)
                w.run(self.D60, "start", env={"THIMSY_FAKE_POWERCUT": "guid:" + mode},
                      check=False)
                self.assertTrue((w.root / ".powercut").exists(), "the cut did not happen")
                self.assertNotIn("6", w.disk("mmcblk1")["parts"])   # nothing else written
                w.reboot()
                w.run(self.D60, "start")
                self.assert_random()
                self.assert_done()
                self.assert_invariant()

    def test_no_random_source_still_makes_games(self) -> None:
        """A bad or repeating random source: nothing is half-written, the games steps still
        run, and the next boot finishes."""
        used = self.w.disk("mmcblk1")["parts"]["4"]
        used["uuid"] = "44444444-0000-4000-8000-000000000004"   # random already, not pinned
        d = self.w.disk("mmcblk1")
        d["parts"]["4"] = used
        fake.save_disk(self.w.root, d)
        for source, warning in (("not a guid", "no random GUID"),
                                ("44444444-0000-4000-8000-000000000004", "already on mmcblk1")):
            with self.subTest(source=source):
                self.w.write("proc/sys/kernel/random/uuid", source + "\n")
                self.w.clear_calls()
                self.w.run(self.D60, "start")
                self.assertNotIn("guid", self.steps())
                self.assertIn(warning, self.w.boot_log())
                self.assertIn("trying again at the next boot", self.w.boot_log())
                self.assertEqual(uuid.UUID(self.w.disk("mmcblk1")["disk_id"]).version, 5)
                self.w.reboot()
        self.assertEqual(self.w.disk("mmcblk1")["parts"]["6"]["type"], BASICDATA)
        self.w.write("proc/sys/kernel/random/uuid", str(uuid.uuid4()) + "\n")
        self.w.clear_calls()
        self.w.run(self.D60, "start")
        self.assertEqual(self.steps(), ["guid"] * 5)   # the disk and entries 1, 2, 3, 5
        self.assert_random()
        self.assert_done()

    def test_emmc_boot_disk_keeps_its_guids(self) -> None:
        d = self.w.disk("mmcblk0")
        d["disk_id"] = self.PINNED_DISK
        fake.save_disk(self.w.root, d)
        self.others["mmcblk0"] = self.w.disk_bytes("mmcblk0")
        self.w.mounted_root("179:4")
        self.w.run(self.D60, "start")
        self.assertEqual(self.writes(), [])
        self.assert_others_untouched()


# --- post-build -------------------------------------------------------------------

@needs_sh
class TestPostBuild(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="test-rcs-pb-"))

    def tearDown(self) -> None:
        shutil.rmtree(str(self.tmp), ignore_errors=True)

    def sh(self, *args: str, env: Optional[Dict[str, str]] = None) -> subprocess.CompletedProcess:
        assert SH is not None
        e = dict(os.environ)
        if env:
            e.update(env)
        return subprocess.run(SH + list(args), env=e, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, timeout=60)

    def part(self, path: Path, body: str) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        write_lf(path, "#!/bin/sh\n" + body)
        os.chmod(path, 0o755)

    def test_runner_order_and_failure(self) -> None:
        board = self.tmp / "board"
        (board / "common").mkdir(parents=True)
        for name in ("post-build.sh", "post-image.sh"):
            shutil.copy(str(LINUX / "board/common" / name), str(board / "common" / name))
        out = self.tmp / "order.txt"
        rec = 'echo "${0##*/} $1" >> "%s"\n' % posix(out)
        self.part(board / "common/post-build.d/10-a.sh", rec)
        self.part(board / "common/post-build.d/30-c.sh", rec)
        self.part(board / "rk3566/post-build.d/20-b.sh", rec)
        self.part(board / "h700/post-build.d/25-x.sh", rec)
        r = self.sh(posix(board / "common/post-build.sh"), "/target", "--family=rk3566")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(out.read_text(encoding="utf-8").split("\n"),
                         ["10-a.sh /target", "20-b.sh /target", "30-c.sh /target", ""])
        out.unlink()
        self.part(board / "common/post-build.d/15-fail.sh", "exit 7\n")
        r = self.sh(posix(board / "common/post-build.sh"), "/target")
        self.assertEqual(r.returncode, 7)
        self.assertEqual(out.read_text(encoding="utf-8"), "10-a.sh /target\n")
        r = self.sh(posix(board / "common/post-image.sh"), "/images")
        self.assertEqual(r.returncode, 0, r.stderr)  # no post-image.d: nothing to run

    def build_props(self, config: str, env: Dict[str, str]) -> Dict[str, str]:
        target = self.tmp / "target"
        target.mkdir(exist_ok=True)
        cfg = self.tmp / ".config"
        write_lf(cfg, config)
        e = {"BR2_CONFIG": posix(cfg), "BR2_EXTERNAL_THIMSY_PATH": ""}
        e.update(env)
        r = self.sh(posix(LINUX / "board/common/post-build.d/20-build-props.sh"), posix(target),
                    env=e)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = {}
        for line in (target / "usr/share/thimsy/build.props").read_text(
                encoding="utf-8").splitlines():
            if line and not line.startswith("#"):
                k, _, v = line.partition("=")
                out[k] = v
        return out

    def test_a_release_tier_with_a_getty_root_login_or_the_developer_tools_stops(self) -> None:
        """What Buildroot's .config really has, not the fragments (defconfig.py --check): its default
        is a getty, which would make a release ro.thimsy.build.type=dev, with SSH on at boot."""
        target = self.tmp / "target"
        target.mkdir()
        cfg = self.tmp / ".config"
        script = posix(LINUX / "board/common/post-build.d/20-build-props.sh")
        env = {"BR2_CONFIG": posix(cfg), "BR2_EXTERNAL_THIMSY_PATH": ""}
        for flavour, extra, args, ok in (
                ("RELEASE", "BR2_TARGET_GENERIC_GETTY=y\n", ("tier", "v8_2"), False),
                ("RELEASE", "BR2_TARGET_ENABLE_ROOT_LOGIN=y\n", ("tier", "v8_2"), False),
                ("RELEASE", "BR2_PACKAGE_THIMSY_DEVTOOLS=y\n", ("tier", "v8_2"), False),
                ("DEV", "BR2_PACKAGE_THIMSY_DEVTOOLS=y\n", ("tier", "v8_2"), True),
                ("RELEASE", "# BR2_PACKAGE_THIMSY_DEVTOOLS is not set\n", ("tier", "v8_2"), True),
                ("RELEASE", "", ("tier", "v8_2"), True),
                ("DEV", "BR2_TARGET_GENERIC_GETTY=y\n", ("tier", "v8_2"), True),
                ("RELEASE", "BR2_TARGET_GENERIC_GETTY=y\n", ("hw", "rk3566", "--family=rk3566"), True)):
            with self.subTest(flavour=flavour, extra=extra, args=args):
                write_lf(cfg, "BR2_THIMSY_FLAVOUR_%s=y\n%s" % (flavour, extra))
                r = self.sh(script, posix(target), *args, env=env)
                self.assertEqual(r.returncode == 0, ok, r.stderr)

    def test_build_props(self) -> None:
        dev = self.build_props('BR2_ARCH="aarch64"\nBR2_TARGET_ENABLE_ROOT_LOGIN=y\n'
                               'BR2_DEFCONFIG="/x/configs/thimsy_v8_2_defconfig"\n',
                               {"THIMSY_VERSION": "0.1.0-alpha1", "SOURCE_DATE_EPOCH": "1764028800"})
        self.assertEqual(dev["ro.thimsy.build.type"], "dev")
        self.assertEqual(dev["ro.thimsy.build.version"], "0.1.0-alpha1")
        self.assertEqual(dev["ro.thimsy.build.target"], "thimsy_v8_2")
        self.assertEqual(dev["ro.thimsy.build.arch"], "aarch64")
        self.assertEqual(dev["ro.thimsy.build.date.utc"], "1764028800")
        self.assertEqual(dev["ro.thimsy.build.date"], "2025-11-25T00:00:00Z")
        rel = self.build_props('# BR2_TARGET_ENABLE_ROOT_LOGIN is not set\n',
                               {"THIMSY_BUILD_TARGET": "thimsy_v8_2_release",
                                "SOURCE_DATE_EPOCH": "0"})
        self.assertEqual(rel["ro.thimsy.build.type"], "release")
        self.assertEqual(rel["ro.thimsy.build.target"], "thimsy_v8_2_release")
        self.assertEqual(rel["ro.thimsy.build.version"], "0.0.0-dev")
        for k, v in rel.items():
            self.assertLessEqual(len(v), 91, k)

    def test_build_date_is_the_commits(self) -> None:
        """Buildroot sets SOURCE_DATE_EPOCH to its own release's date, so every build had that
        Build Date: build.sh passes HEAD's commit time beside it."""
        props = self.build_props("", {"THIMSY_BUILD_EPOCH": "1764028800",
                                      "SOURCE_DATE_EPOCH": "1794940300"})
        self.assertEqual(props["ro.thimsy.build.date.utc"], "1764028800")
        self.assertEqual(props["ro.thimsy.build.date"], "2025-11-25T00:00:00Z")
        props = self.build_props("", {"THIMSY_BUILD_EPOCH": "", "SOURCE_DATE_EPOCH": "1764028800"})
        self.assertEqual(props["ro.thimsy.build.date.utc"], "1764028800")
        target = self.tmp / "bad-epoch"
        target.mkdir()
        r = self.sh(posix(LINUX / "board/common/post-build.d/20-build-props.sh"), posix(target),
                    env={"BR2_CONFIG": "", "BR2_EXTERNAL_THIMSY_PATH": "", "THIMSY_BUILD_EPOCH": "today"})
        self.assertNotEqual(r.returncode, 0)
        self.assertIn(b"THIMSY_BUILD_EPOCH", r.stderr)
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertIn('BUILD_EPOCH="$(git -C "$REPO" log -1 --format=%ct HEAD', build)
        self.assertIn('-e THIMSY_BUILD_EPOCH="$BUILD_EPOCH"', build)
        self.assertRegex(build, r"(?m)^  export THIMSY_BUILD_TARGET .* THIMSY_BUILD_EPOCH$")

    def test_build_props_in_build_shs_container(self) -> None:
        """build-integration-2: in build.sh's container the external tree is linux/ alone (no
        .git), so the version and the commit come from what build.sh passes."""
        sha = "0123456789abcdef0123456789abcdef01234567"
        props = self.build_props('# BR2_TARGET_ENABLE_ROOT_LOGIN is not set\n',
                                 {"THIMSY_VERSION": "v0.1.0-alpha1", "THIMSY_GIT_SHA": sha,
                                  "BR2_EXTERNAL_THIMSY_PATH": posix(self.tmp), "SOURCE_DATE_EPOCH": "0"})
        self.assertEqual(props["ro.thimsy.build.version"], "v0.1.0-alpha1")
        self.assertEqual(props["ro.thimsy.build.commit"], sha[:12])
        bad = self.build_props("", {"THIMSY_GIT_SHA": "unknown", "SOURCE_DATE_EPOCH": "0"})
        self.assertEqual(bad["ro.thimsy.build.commit"], "")
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertIn('-e THIMSY_VERSION="$VERSION"', build)
        self.assertIn("export THIMSY_BUILD_TARGET THIMSY_GIT_SHA THIMSY_VERSION", build)

    def test_build_props_with_androids_names(self) -> None:
        """S-7 (CU-REG-BUILD): ro.thimsy.version, ro.thimsy.release and ro.thimsy.commit in
        mods/05-version.sh's form, which NanoSysInfo.h reads on both builds."""
        env = {"SOURCE_DATE_EPOCH": "0", "THIMSY_RELEASE": "test 48", "THIMSY_COMMIT": "4bf96ed-dirty"}
        for version, want in (("v0.1.0-alpha1-12-gabcdef0-dirty", "0.1.0-alpha1"), ("v0.2.0", "0.2.0"),
                              ("1.0", "1.0"), ("abcdef0", "0.0.0-dev"), ("abcdef0-dirty", "0.0.0-dev"),
                              ("", "0.0.0-dev"), ("v.1.0.0-ANBERNICRGCUBE-1188-gb038aa14", "0.0.0-dev"),
                              ("v.1.0.0-ANBERNICRGCUBE", "0.0.0-dev"), ("0123abc", "0.0.0-dev")):
            with self.subTest(version=version):
                props = self.build_props("", dict(env, THIMSY_VERSION=version))
                self.assertEqual(props["ro.thimsy.version"], want)
                self.assertEqual(props["ro.thimsy.release"], "test 48")
                self.assertEqual(props["ro.thimsy.commit"], "4bf96ed-dirty")
        props = self.build_props("", {"SOURCE_DATE_EPOCH": "0", "THIMSY_VERSION": "v0.3.0",
                                      "THIMSY_OS_VERSION": "1.0a"})
        self.assertEqual(props["ro.thimsy.version"], "1.0a")
        # No release given and no commit to read: the lines are left out, as on Android.
        self.assertNotIn("ro.thimsy.release", props)
        self.assertNotIn("ro.thimsy.commit", props)
        for bad_commit in ("unknown", "123", "4bf96ed-dirty-dirty"):
            props = self.build_props("", {"SOURCE_DATE_EPOCH": "0", "THIMSY_COMMIT": bad_commit})
            self.assertNotIn("ro.thimsy.commit", props, bad_commit)
        # A release Android's rule refuses stops the build.
        target = self.tmp / "target-bad"
        target.mkdir()
        for bad in ("two  spaces", " lead", "semi;colon", "x" * 41):
            r = self.sh(posix(LINUX / "board/common/post-build.d/20-build-props.sh"), posix(target),
                        env={"BR2_CONFIG": "", "BR2_EXTERNAL_THIMSY_PATH": "", "THIMSY_RELEASE": bad})
            self.assertNotEqual(r.returncode, 0, bad)
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        for name in ("THIMSY_COMMIT", "THIMSY_RELEASE", "THIMSY_OS_VERSION"):
            self.assertIn('-e %s="$' % name, build)
        # build.sh's default version comes only from a Linux release tag (v and a digit), never
        # from the stock firmware's v.1.0.0-ANBERNICRGCUBE.
        self.assertIn("describe --tags --match 'v[0-9]*' --abbrev=0", build)

    @needs_links
    def test_os_release_names_thimsy(self) -> None:
        """W40-D10 (research 3.3): Buildroot writes NAME=Buildroot into os-release and no
        fragment can name the system instead, so 20-build-props.sh rewrites it. PortMaster's
        device_info.txt takes CFW_NAME from the first of OS_NAME, NAME, ID and CFW_VERSION
        from OS_VERSION, then VERSION_ID: the result must give Thimsy and Thimsy's version,
        with Buildroot's other lines kept."""
        buildroot = ('NAME=Buildroot\nVERSION=2026.08.2\nID=buildroot\nVERSION_ID=2026.08\n'
                     'PRETTY_NAME="Buildroot 2026.08"\nOS_NAME=Buildroot\nOS_VERSION=2026.08\n'
                     # A tab-indented NAME= is dropped too (a bracket \t is not a
                     # tab), and a line merely starting with t is kept.
                     '\tNAME=Buildroot\nexport\tOS_NAME=Buildroot\ntID=kept-t\n'
                     'BUILD_ID=kept\n')

        def run(target: Path, version: str = "v0.2.0") -> Dict[str, str]:
            r = self.sh(posix(LINUX / "board/common/post-build.d/20-build-props.sh"),
                        posix(target),
                        env={"BR2_CONFIG": "", "BR2_EXTERNAL_THIMSY_PATH": "",
                             "THIMSY_VERSION": version, "SOURCE_DATE_EPOCH": "0"})
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(os.readlink(str(target / "etc/os-release")),
                             "../usr/lib/os-release")
            out = {}
            for line in (target / "etc/os-release").read_text(encoding="utf-8").splitlines():
                k, _, v = line.partition("=")
                out[k] = v.strip('"')
            return out

        def cfw(fields: Dict[str, str]) -> Any:
            # device_info.txt's generic fallbacks, in its order.
            name = next(fields[k] for k in ("OS_NAME", "NAME", "ID") if fields.get(k))
            ver = next(fields[k] for k in ("OS_VERSION", "VERSION_ID", "VERSION")
                       if fields.get(k))
            return name, ver

        # Buildroot's file as a plain /etc/os-release.
        target = self.tmp / "os-etc"
        (target / "etc").mkdir(parents=True)
        write_lf(target / "etc/os-release", buildroot)
        fields = run(target)
        self.assertEqual(cfw(fields), ("Thimsy", "0.2.0"))
        self.assertEqual(fields["NAME"], "Thimsy")
        self.assertEqual(fields["ID"], "thimsy")
        self.assertEqual(fields["VERSION"], "0.2.0")
        self.assertEqual(fields["VERSION_ID"], "0.2.0")
        self.assertEqual(fields["PRETTY_NAME"], "Thimsy 0.2.0")
        self.assertNotIn("OS_NAME", fields)       # would shadow NAME for CFW_NAME
        self.assertNotIn("OS_VERSION", fields)    # would shadow VERSION_ID for CFW_VERSION
        self.assertEqual(fields["BUILD_ID"], "kept")
        self.assertEqual(fields["tID"], "kept-t")
        self.assertNotIn("Buildroot", (target / "usr/lib/os-release").read_text())
        # Re-runnable (Buildroot runs post-build on every make): the same file again,
        # the kept line kept once.
        self.assertEqual(run(target), fields)

        # Buildroot's file at /usr/lib/os-release, /etc a link to it: the link is
        # remade, never written through (an absolute one would land on the build host).
        target = self.tmp / "os-lib"
        (target / "etc").mkdir(parents=True)
        (target / "usr/lib").mkdir(parents=True)
        write_lf(target / "usr/lib/os-release", buildroot)
        os.symlink("/usr/lib/os-release", str(target / "etc/os-release"))
        fields = run(target, "v0.3.0-alpha1")
        self.assertEqual(cfw(fields), ("Thimsy", "0.3.0-alpha1"))
        # The kept lines are the target's own: the absolute link names the build
        # host's os-release from here, and reading through it would keep the
        # host's lines (its ID_LIKE, its URLs) and lose BUILD_ID.
        self.assertEqual(fields["BUILD_ID"], "kept")
        self.assertNotIn("ID_LIKE", fields)

        # Neither file: one is made, with the dev version when no tag names one.
        target = self.tmp / "os-none"
        target.mkdir()
        self.assertEqual(cfw(run(target, "")), ("Thimsy", "0.0.0-dev"))

        # A version with a newline would break out of the quoting into a line
        # of its own in a file control.txt sources: refused, not escaped.
        target = self.tmp / "os-newline"
        target.mkdir()
        r = self.sh(posix(LINUX / "board/common/post-build.d/20-build-props.sh"),
                    posix(target),
                    env={"BR2_CONFIG": "", "BR2_EXTERNAL_THIMSY_PATH": "",
                         "THIMSY_VERSION": "v0.2.0", "SOURCE_DATE_EPOCH": "0",
                         "THIMSY_OS_VERSION": "1.0\nEVIL=$(id)"})
        self.assertNotEqual(r.returncode, 0)
        self.assertFalse((target / "usr/lib/os-release").exists())

    def busybox_root(self, target: Path) -> None:
        """Buildroot's merged /usr with BusyBox's links, as its install makes them."""
        for d in ("etc", "usr/bin", "usr/sbin"):
            (target / d).mkdir(parents=True, exist_ok=True)
        os.symlink("usr/bin", str(target / "bin"))
        os.symlink("usr/sbin", str(target / "sbin"))
        write_lf(target / "usr/bin/busybox", "#!/bin/sh\n")
        os.chmod(str(target / "usr/bin/busybox"), 0o755)
        os.symlink("../bin/busybox", str(target / "usr/sbin/init"))

    @needs_links
    def test_init_is_made_and_must_run(self) -> None:
        """Every command line has init=/init, and the kernel panics when that program fails."""
        script = posix(LINUX / "board/common/post-build.d/30-permissions.sh")
        target = self.tmp / "target"
        self.busybox_root(target)
        for _ in range(2):  # re-runnable
            r = self.sh(script, posix(target), env={"BR2_CONFIG": ""})
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(os.readlink(str(target / "init")), "sbin/init")
        # Our own program, later: kept.
        (target / "init").unlink()
        write_lf(target / "init", "#!/bin/sh\n")
        os.chmod(str(target / "init"), 0o755)
        r = self.sh(script, posix(target), env={"BR2_CONFIG": ""})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse((target / "init").is_symlink())

        def fails(why: str) -> None:
            r = self.sh(script, posix(target), env={"BR2_CONFIG": ""})
            self.assertNotEqual(r.returncode, 0, why)
            self.assertIn(b"/init", r.stderr, why)

        os.chmod(str(target / "init"), 0o644)
        fails("a file that is not executable")
        (target / "init").unlink()
        os.chmod(str(target / "usr/bin/busybox"), 0o644)
        fails("a BusyBox that is not executable")
        os.chmod(str(target / "usr/bin/busybox"), 0o755)
        (target / "usr/sbin/init").unlink()
        fails("no init applet")
        os.symlink("/bin/sh", str(target / "usr/sbin/init"))
        fails("a link out of the root, to the build host's own program")

    def test_every_command_line_starts_init(self) -> None:
        """30-permissions.sh's /init is the one the FIT's and QEMU's command lines name."""
        for rel in ("tools/fit.py", "board/qemu-aarch64-virt/run-qemu.sh"):
            text = (LINUX / rel).read_text(encoding="utf-8")
            self.assertRegex(text, r"[ \"]init=/init ", rel)
            self.assertEqual(set(re.findall(r"\binit=(/[a-z/]*)", text)), {"/init"}, rel)

    def test_no_build_files_in_the_root(self) -> None:
        script = posix(LINUX / "board/common/post-build.d/35-no-build-files.sh")
        target = self.tmp / "target"
        # Names that are the image's own: PortMaster's, a keymap, Nano's.
        for f in ("usr/share/x/.gitkeep", "usr/share/x/.thimsy-pin", "usr/share/keymaps/us.map",
                  "usr/share/x/files-list.txt"):
            (target / f).parent.mkdir(parents=True, exist_ok=True)
            write_lf(target / f, "x\n")
        r = self.sh(script, posix(target))
        self.assertEqual(r.returncode, 0, r.stderr)
        for f in ("usr/lib/joey64/.stamp_built", "usr/lib/joey64/.applied_patches_list",
                  "usr/share/thimsy/system/etc/.files-list-host.before", "usr/share/a b/.files-list.txt",
                  "usr/share/ppsspp/assets/debugger/.git", "usr/share/y/.git/config",
                  "usr/share/ppsspp/assets/debugger/static/js/main.fe87e942.js.map",
                  "usr/share/ppsspp/assets/debugger/static/css/main.3eab8a01.css.map",
                  ".br2-external.mk"):
            (target / f).parent.mkdir(parents=True, exist_ok=True)
            write_lf(target / f, "x\n")
            r = self.sh(script, posix(target))
            self.assertNotEqual(r.returncode, 0, f)
            self.assertIn(b"  /" + f.replace("/config", "").encode(), r.stderr)
            (target / f).unlink()
            if f.endswith("/.git/config"):
                (target / f).parent.rmdir()
        r = self.sh(script, posix(target))
        self.assertEqual(r.returncode, 0, r.stderr)

    @needs_links
    def test_no_other_packages_tool_is_busyboxs_too(self) -> None:
        """BOOT-1S 1.5: sh runs BusyBox's own tools before any program of that name."""
        script = posix(LINUX / "board/common/post-build.d/36-busybox-applets.sh")
        target, build = self.tmp / "target", self.tmp / "build"
        self.busybox_root(target)
        os.symlink("busybox", str(target / "usr/bin/mkdir"))
        write_lf(target / "usr/bin/lsblk", "util-linux's\n")

        def run(options: str, links: str, version: str = "1.38.0") -> "subprocess.CompletedProcess[bytes]":
            d = build / ("busybox-" + version)
            d.mkdir(parents=True, exist_ok=True)
            write_lf(d / ".config", options)
            write_lf(d / "busybox.links", links)
            return self.sh(script, posix(target), env={"BUILD_DIR": posix(build)})

        self.assertEqual(self.sh(script, posix(target), env={"BUILD_DIR": posix(build)}).returncode, 0)
        on = "CONFIG_FEATURE_SH_STANDALONE=y\n"
        # /sbin/init and /bin/mkdir are BusyBox's; sum is in no folder.
        r = run(on, "/sbin/init\n/bin/mkdir\n/usr/bin/sum\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        r = run(on, "/sbin/init\n/bin/mkdir\n/usr/bin/lsblk\n")
        self.assertEqual(r.returncode, 1)
        self.assertTrue(r.stderr.rstrip().endswith(b"build busybox again: lsblk"), r.stderr)
        # The hardware pack's BusyBox has a plain sh: nothing to check.
        self.assertEqual(run("# CONFIG_FEATURE_SH_STANDALONE is not set\n", "/usr/bin/lsblk\n").returncode, 0)

    @needs_links
    def test_permissions_and_getty(self) -> None:
        target = self.tmp / "target"
        shutil.copytree(str(OVERLAYS[0]), str(target))
        self.busybox_root(target)
        (target / "root").mkdir()
        scripts = [p for p in (target / "etc/init.d").rglob("*") if p.is_file()]
        # Not the development overlay's: an init script, whose folder the loop above covers.
        scripts += [target / h[len(check_rcs.OVERLAY) + 1:] for h in check_rcs.HELPERS
                    if h.startswith(check_rcs.OVERLAY + "/")]
        for p in scripts:
            os.chmod(str(p), 0o644)
        cfg = self.tmp / ".config"
        script = posix(LINUX / "board/common/post-build.d/30-permissions.sh")
        cfg.write_text('BR2_TARGET_GENERIC_GETTY=y\nBR2_TARGET_GENERIC_GETTY_PORT="ttyS2"\n'
                       'BR2_TARGET_GENERIC_GETTY_BAUDRATE="1500000"\n', encoding="utf-8")
        for _ in range(2):  # idempotent: one getty line
            r = self.sh(script, posix(target), env={"BR2_CONFIG": posix(cfg)})
            self.assertEqual(r.returncode, 0, r.stderr)
        tab = (target / "etc/inittab").read_text(encoding="utf-8")
        self.assertEqual(tab.count("ttyS2::respawn:/sbin/getty -L ttyS2 1500000 vt100"), 1)
        self.assertEqual(os.readlink(str(target / "etc/localtime")),
                         "/storage/.config/thimsy/localtime")
        # Not in /tmp, Buildroot's place for it: a game or an app has its own (ROOT-ORDERS-2).
        self.assertEqual(os.readlink(str(target / "etc/resolv.conf")), "/run/resolv.conf")
        # /root stays a directory (Buildroot's device table has "/root d 700"; S00base
        # bind-mounts root's home over it), even where an earlier build made it a link.
        self.assertTrue((target / "root").is_dir())
        self.assertFalse((target / "root").is_symlink())
        os.rmdir(str(target / "root"))
        os.symlink("/storage/.config/thimsy/home/root", str(target / "root"))
        r = self.sh(script, posix(target), env={"BR2_CONFIG": posix(cfg)})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse((target / "root").is_symlink())
        self.assertTrue((target / "root").is_dir())
        if os.name != "nt":
            self.assertEqual((target / "root").stat().st_mode & 0o777, 0o700)
        self.assertTrue((target / "storage").is_dir())
        if os.name != "nt":
            for p in scripts:
                self.assertEqual(p.stat().st_mode & 0o777, 0o755, p)
        cfg.write_text("# BR2_TARGET_GENERIC_GETTY is not set\n", encoding="utf-8")
        r = self.sh(script, posix(target), env={"BR2_CONFIG": posix(cfg)})
        self.assertEqual(r.returncode, 0, r.stderr)
        # A release's inittab is the overlay's own (check_rcs holds that to its four entries).
        self.assertEqual((target / "etc/inittab").read_bytes(), (OVERLAYS[0] / "etc/inittab").read_bytes())


if __name__ == "__main__":
    unittest.main()
