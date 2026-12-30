# SPDX-License-Identifier: MIT
"""Compressed memory and the swap file in a virtual machine (DECISIONS.md CU-MEMORY).

What the fake kernel of thimsy-swap's own tests (rust/crates/thimsy-swap) cannot show: the real zram,
dm-crypt, loop and exFAT doing what thimsy-swap counts on. Three starts of one small aarch64 machine
without acceleration (some ten minutes each): all of swap/init.sh, the same up to a power cut with memory
on the card, and the start after it. Between the two the raw card is searched for the text that was in
memory.

It changes nothing outside --work and asks for no rights: the machine is an ordinary process.

    python3 swap_guest.py --kernel Image --rootfs rootfs.tar --swap thimsy-swap --guest guest --work DIR

--kernel needs the options of board/common/linux.d/swap.fragment, exFAT, virtio-blk and an initramfs.
What of them are modules goes in with --modules (what modules_install made); D15swap's own lines load
them, so a kernel with STATIC_USERMODEHELPER, as ROCKNIX's, shows whether that is all of them. --rootfs is
an image's root (BusyBox, the C library, the exFAT tools are taken from it); --swap is thimsy-swap and
--guest the test's own program, examples/swap-guest of the same crate, both for aarch64. The linker is any
C compiler for it, such as the image's (output/host/bin/aarch64-*-gcc):

    cd rust && export CARGO_TARGET_DIR=... CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER=...
    export PATH="$(bash toolchain.sh):$PATH"
    cargo build --release --target aarch64-unknown-linux-gnu -p thimsy-swap --bins --example swap-guest

They are then in $CARGO_TARGET_DIR/aarch64-unknown-linux-gnu/release, the second in examples/.
Exit 0 when every check of every start passed.
"""
from __future__ import annotations

import argparse
import gzip
import mmap
import os
import re
import stat
import subprocess
import sys
import tarfile
import time
from pathlib import Path
from typing import Dict, List, Optional, Tuple

HERE = Path(__file__).resolve().parent
D15SWAP = HERE.parent.parent / "board/common/rootfs-overlay/etc/init.d/deferred/D15swap"
KNOWN = b"THIMSY-KNOWN-TEXT-"
CONTROL = b"THIMSY-CONTROL"   # in an ordinary file, so the search is known to find what is there
WANTED = re.compile(r"^(usr/)?(bin/(busybox|sh)|sbin/(mkfs|fsck)\.exfat|"
                    r"lib/(ld-linux-aarch64\.so\.1|lib(c|m|resolv|crypt|gcc_s)\.so[.0-9]*))$")
APPLETS = ("mount umount mkdir cat ls grep awk sed sleep df du dmesg touch find rm dd sync poweroff head wc test sh "
           "id mknod ln modprobe").split()


class Cpio:
    """An initramfs in the "newc" format (Documentation/driver-api/early-userspace)."""

    def __init__(self) -> None:
        self.out = bytearray()
        self.seen: set = set()

    def add(self, name: str, mode: int, data: bytes = b"", dev: Tuple[int, int] = (0, 0)) -> None:
        if name in self.seen:
            return
        self.seen.add(name)
        parent = name.rpartition("/")[0]
        if parent and parent not in self.seen:
            self.add(parent, stat.S_IFDIR | 0o755)
        fields = [len(self.seen), mode, 0, 0, 1, 0, len(data), 0, 0, dev[0], dev[1], len(name) + 1, 0]
        self.out += b"070701" + b"".join(b"%08X" % f for f in fields) + name.encode() + b"\0"
        self.out += b"\0" * (-len(self.out) % 4)
        self.out += data + b"\0" * (-len(data) % 4)

    def bytes(self) -> bytes:
        self.add("TRAILER!!!", 0)
        return bytes(self.out)


def load_script() -> bytes:
    """D15swap's lines that load the modules, as they are."""
    text = D15SWAP.read_text(encoding="utf-8")
    return ("R= MODPROBE=modprobe\n" + text[text.index("\t_mods="):text.index("\tdone\n") + 6]).encode()


def initramfs(rootfs: Path, files: Dict[str, Path], modules: Optional[Path] = None) -> bytes:
    c = Cpio()
    c.add("load", stat.S_IFREG | 0o644, load_script())
    for f in sorted(modules.rglob("*")) if modules else []:
        if f.is_file() and not f.is_symlink():
            c.add("usr/" + f.relative_to(modules).as_posix(), stat.S_IFREG | 0o644, f.read_bytes())
    for link in ("bin", "sbin", "lib"):
        c.add(link, stat.S_IFLNK | 0o777, ("usr/" + link).encode())
    c.add("lib64", stat.S_IFLNK | 0o777, b"usr/lib")
    c.add("usr/lib64", stat.S_IFLNK | 0o777, b"lib")
    for d in ("proc", "sys", "dev", "run", "tmp", "storage"):
        c.add(d, stat.S_IFDIR | 0o755)
    c.add("dev/console", stat.S_IFCHR | 0o600, dev=(5, 1))
    with tarfile.open(str(rootfs)) as tar:
        for m in tar:
            name = m.name[2:] if m.name.startswith("./") else m.name
            if not WANTED.match(name):
                continue
            if m.issym():
                c.add(name, stat.S_IFLNK | 0o777, m.linkname.encode())
            elif m.isfile():
                c.add(name, stat.S_IFREG | 0o755, tar.extractfile(m).read())
    for name, path in files.items():
        c.add(name, stat.S_IFREG | 0o755, path.read_bytes().replace(b"\r\n", b"\n") if name == "init" else path.read_bytes())
    for a in APPLETS:
        c.add("usr/bin/" + a, stat.S_IFLNK | 0o777, b"busybox")
    return c.bytes()


def start(a: argparse.Namespace, phase: str, disk: Path, initrd: Path) -> str:
    """One start. Ends the machine at once when it says GUEST-CUT, as a power cut does."""
    log = a.work / (phase + ".log")
    # cache=unsafe: what the guest wrote is in this computer's memory, which the end of QEMU does not
    # touch. So a cut loses what the guest had not written, and nothing waits for this computer's disk.
    cmd = [a.qemu, "-M", "virt,gic-version=3", "-cpu", "max", "-smp", "2", "-m", str(a.memory), "-nographic", "-nic", "none", "-no-reboot",
           "-kernel", str(a.kernel), "-initrd", str(initrd), "-append", "console=ttyAMA0 panic=-1 phase=" + phase +
           (" watch=%d" % a.watch if a.watch else ""),
           "-drive", "if=none,id=d,format=raw,cache=unsafe,file=" + str(disk), "-device", "virtio-blk-device,drive=d"]
    with log.open("wb") as out:
        p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT)
        try:
            end = time.monotonic() + a.timeout
            while p.poll() is None and time.monotonic() < end:
                if b"GUEST-CUT" in log.read_bytes():
                    break
                time.sleep(1)
        finally:
            if p.poll() is None:
                p.kill()
            p.wait()
    text = log.read_bytes().decode("utf-8", "replace").replace("\r", "")
    print("== %s\n%s" % (phase, "\n".join(l for l in text.splitlines() if re.match(r"PASS|FAIL|     |GUEST|.*(BUG|WARNING|panic|Oops)", l))))
    return text


def holds(disk: Path, what: bytes) -> bool:
    with disk.open("rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
        return m.find(what) >= 0


def main(argv: List[str]) -> int:
    p = argparse.ArgumentParser(description=(__doc__ or "").splitlines()[0])
    for name in ("kernel", "rootfs", "swap", "guest", "work"):
        p.add_argument("--" + name, type=Path, required=True)
    p.add_argument("--modules", type=Path, help="INSTALL_MOD_PATH of the kernel's modules (lib/modules below it)")
    p.add_argument("--qemu", default="qemu-system-aarch64")
    p.add_argument("--memory", type=int, default=512, help="MB (512)")
    p.add_argument("--drive", type=int, default=2600, help="MB (2600)")
    p.add_argument("--timeout", type=int, default=3600, help="seconds for each start")
    p.add_argument("--watch", type=int, default=0, help="seconds: say so often in the log where each program waits")
    p.add_argument("--phase", choices=("all", "cut"), help="only this one (cut: with the start after it)")
    a = p.parse_args(argv)
    a.work.mkdir(parents=True, exist_ok=True)
    initrd = a.work / "initrd.gz"
    initrd.write_bytes(gzip.compress(initramfs(a.rootfs, {
        "init": HERE / "swap" / "init.sh", "usr/bin/guest": a.guest, "usr/libexec/thimsy/swap": a.swap}, a.modules), 1))
    failed: List[str] = []
    disk = a.work / "drive.img"

    def run(phase: str, last: str) -> None:
        text = start(a, phase, disk, initrd)
        failed.extend("%s: %s" % (phase, l) for l in text.splitlines() if l.startswith("FAIL"))
        failed.extend("%s: %s" % (phase, l) for l in text.splitlines() if re.search(r"BUG:|WARNING:|Oops|Kernel panic", l))
        if last not in text:
            failed.append("%s: it did not come to its end" % phase)

    def no_text(phase: str) -> None:
        if not holds(disk, CONTROL):
            failed.append(phase + ": the search of the raw card does not work")
        elif holds(disk, KNOWN):
            failed.append(phase + ": text that was in memory is on the card")
        else:
            print("PASS the raw card has none of the text that was in memory")

    def new_disk() -> None:
        with disk.open("wb") as f:
            f.truncate(a.drive * 1024 * 1024)

    if a.phase != "cut":
        new_disk()
        run("all", "GUEST-DONE")
        no_text("all")
    if a.phase != "all":
        new_disk()
        run("cut", "GUEST-CUT")
        no_text("cut")
        run("after", "GUEST-DONE")
    for f in failed:
        print("FAILED " + f)
    print("%d failed" % len(failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
