#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fake system tools for test_rcs.py, and the fake kernel's view of disks.

    rcs_fake_tool.py TOOL ARGS...

The init scripts run tools through THIMSY_TOOLDIR; test_rcs.py puts a small
sh wrapper per tool there that execs this file. Each call is appended to
THIMSY_FAKE_LOG as one tab-separated line. Only sfdisk, partx, mkfs.exfat, resize2fs and
thimsy-readfile (not logged: it only reads) are here; test_rcs.py writes
the trivial tools as sh scripts (a Python start per call is slow on Windows).

Disks. ``$THIMSY_ROOT/dev/<disk>`` is a JSON file holding a GPT:
    {"kind": "disk", "name", "sector_size", "size_sectors", "first_lba",
     "last_lba", "removable_type": "SD"|"MMC"|null, "major", "minor",
     "disk_id" (optional), "parts": {"<n>": {"start", "size", "type", "uuid",
     "name", "fs", "attrs" (optional, as sfdisk prints it)}}}
and ``$THIMSY_ROOT/dev/<partition>`` is {"kind": "part", "disk", "n"}.
``sync_kernel_view`` writes the matching /sys/class/block tree, as the
kernel does at boot. sfdisk changes the table only: the kernel refuses to
read it again while the disk is in use, as a boot disk always is. partx adds
one partition to the tree (``blkpg_add``), without the PARTNAME and PARTUUID
only a read of the table gives, or gives one it has its new size
(``blkpg_resize``). resize2fs grows the ext4 superblock at a partition's start to
the size the tree has for it.

A disk may also have bytes: ``$THIMSY_ROOT/dev/<disk>.img``, a sparse file
as large as the disk. Then the sh fake ``dd`` reads it for ``if=<disk>``,
the fake mkfs.exfat writes a small exFAT (boot regions and a root
directory with the volume label) at the partition's start, and the fake
sfdisk, when it creates an entry, records the filesystem it finds at the start
in the entry's "fs" (what the kernel would see there). D60firstboot's
re-adoption of an old library is tested this way (device-safety-2).

GUIDs (OA-9). sfdisk --disk-id and --part-uuid change the table only, not
the kernel's view (PARTUUID= in uevents), as on a device until the next
boot. ``$THIMSY_ROOT/proc/sys/kernel/random/uuid`` is the kernel's random
source: after each GUID write the fake writes a fresh version 4 GUID there,
since a real read gives a new one every time.

Power cuts. THIMSY_FAKE_POWERCUT="STEP:MODE" cuts the power at the first
call of STEP (guid: --disk-id or --part-uuid; relocate, create, mkfs; grow:
sfdisk's new size for an entry; update: partx --update; resize: resize2fs;
retype: --part-type of any entry but info; retire: --part-type of the entry
named info): MODE "before" drops the
call's effect, "after" keeps it, "torn" (mkfs, resize) leaves a filesystem
that was started and not finished (resize: whole, and grown by half). The cut writes $THIMSY_ROOT/.powercut;
while it exists every fake tool fails without an effect, so nothing after
the cut reaches the disk, as on a device. A test "reboots" by removing it,
emptying /run and calling sync_kernel_view.

"""
from __future__ import annotations

import json
import os
import stat
import struct
import sys
import uuid
from pathlib import Path
from typing import Any, Dict, List, Optional

RESERVED = "8DA63339-0007-60C0-C436-083AC8230908"
BASICDATA = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"
DISK_ID = "00000000-1111-2222-3333-444444444444"


def write_lf(path: Path, text: str) -> None:
    """Write text with LF line endings (Path.write_text has no newline= before 3.10)."""
    with open(str(path), "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


# --- the fake kernel -----------------------------------------------------------

def part_name(disk: str, n: int) -> str:
    return f"{disk}p{n}" if disk[-1:].isdigit() else f"{disk}{n}"


def _write(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    write_lf(path, text)


def _rmtree(path: Path) -> None:
    if not path.exists():
        return
    for p in sorted(path.rglob("*"), key=lambda q: len(q.parts), reverse=True):
        if p.is_dir():
            p.rmdir()
        else:
            p.unlink()
    path.rmdir()


def load_disk(root: Path, disk: str) -> Dict[str, Any]:
    return json.loads((root / "dev" / disk).read_text(encoding="utf-8"))


def save_disk(root: Path, d: Dict[str, Any]) -> None:
    path = root / "dev" / d["name"]
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text(json.dumps(d, indent=1, sort_keys=True), encoding="utf-8")
    os.replace(tmp, path)


def _add_part(root: Path, d: Dict[str, Any], n: int, names: bool) -> None:
    """The kernel's partition N of D: its /sys/class/block folders and its node. NAMES: the
    PARTNAME and PARTUUID of its entry are in the uevent."""
    cls = root / "sys" / "class" / "block"
    ssz = d["sector_size"]
    p = d["parts"][str(n)]
    name = part_name(d["name"], n)
    minor = d["minor"] + n
    ue = (f"MAJOR={d['major']}\nMINOR={minor}\nDEVNAME={name}\nDEVTYPE=partition\n"
          f"DISKSEQ=1\nPARTN={n}\n")
    if names:
        if p.get("name"):
            ue += f"PARTNAME={p['name']}\n"
        ue += f"PARTUUID={p['uuid'].lower()}\n"
    for base in (cls / d["name"] / name, cls / name):
        _write(base / "partition", f"{n}\n")
        _write(base / "dev", f"{d['major']}:{minor}\n")
        _write(base / "start", f"{p['start'] * ssz // 512}\n")
        _write(base / "size", f"{p['size'] * ssz // 512}\n")
        _write(base / "uevent", ue)
    _write(root / "dev" / name, json.dumps({"kind": "part", "disk": d["name"], "n": n}))


def blkpg_add(root: Path, disk: str, n: int) -> bool:
    """BLKPG_ADD_PARTITION for entry N. False (EBUSY) when the kernel has a partition N or
    one that overlaps it (block/partitions/core.c's bdev_add_partition)."""
    d = load_disk(root, disk)
    p = d["parts"][str(n)]
    unit = d["sector_size"] // 512
    first, end = p["start"] * unit, (p["start"] + p["size"]) * unit
    for start in (root / "sys" / "class" / "block" / disk).glob("*/start"):
        a = int(start.read_text(encoding="utf-8"))
        b = a + int((start.parent / "size").read_text(encoding="utf-8"))
        if start.parent.name == part_name(disk, n) or (first < b and a < end):
            return False
    _add_part(root, d, n, names=False)
    return True


def blkpg_resize(root: Path, disk: str, n: int) -> None:
    """BLKPG_RESIZE_PARTITION: the kernel's partition N gets its entry's size."""
    d = load_disk(root, disk)
    text = "%d\n" % (d["parts"][str(n)]["size"] * d["sector_size"] // 512)
    name = part_name(disk, n)
    cls = root / "sys" / "class" / "block"
    for base in (cls / disk / name, cls / name):
        _write(base / "size", text)


def sync_kernel_view(root: Path, disk: str) -> None:
    """Make /sys/class/block and /dev match the disk's GPT, as a boot does."""
    d = load_disk(root, disk)
    cls = root / "sys" / "class" / "block"
    ddir = cls / disk
    ssz = d["sector_size"]
    for child in list(ddir.iterdir()) if ddir.exists() else []:
        if child.is_dir() and child.name.startswith(disk) and child.name != disk:
            _rmtree(child)
            _rmtree(cls / child.name)
            node = root / "dev" / child.name
            if node.exists():
                node.unlink()
    _write(ddir / "dev", f"{d['major']}:{d['minor']}\n")
    _write(ddir / "size", f"{d['size_sectors'] * ssz // 512}\n")
    _write(ddir / "uevent", f"MAJOR={d['major']}\nMINOR={d['minor']}\n"
                            f"DEVNAME={disk}\nDEVTYPE=disk\n")
    if d.get("removable_type"):
        _write(ddir / "device" / "type", d["removable_type"] + "\n")
    for key in sorted(d["parts"], key=int):
        _add_part(root, d, int(key), names=True)


# --- bytes: sparse disk images and a small exFAT ---------------------------------

def image_path(root: Path, disk: str) -> Path:
    return root / "dev" / (disk + ".img")


def make_sparse(path: Path, size: int) -> bool:
    """Create PATH as a sparse file of SIZE bytes. False when it can't be sparse
    (writing far into it would then fill it with zeros)."""
    with open(str(path), "wb") as f:
        if os.name == "nt":
            import ctypes
            import msvcrt
            from ctypes import wintypes
            k32 = ctypes.WinDLL("kernel32", use_last_error=True)
            k32.DeviceIoControl.argtypes = [
                wintypes.HANDLE, wintypes.DWORD, wintypes.LPVOID, wintypes.DWORD,
                wintypes.LPVOID, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD),
                wintypes.LPVOID]
            done = wintypes.DWORD()
            fsctl_set_sparse = 0x000900C4
            if not k32.DeviceIoControl(msvcrt.get_osfhandle(f.fileno()), fsctl_set_sparse,
                                       None, 0, None, 0, ctypes.byref(done), None):
                return False
            # Python's truncate() on Windows (_chsize) writes the zeros out; a
            # write at the end of a sparse file does not.
            f.seek(size - 1)
            f.write(bytes(1))
        else:
            f.truncate(size)
    return True


def patch_bytes(path: Path, offset: int, data: bytes) -> None:
    with open(str(path), "r+b") as f:
        f.seek(offset)
        f.write(data)


def read_bytes(path: Path, offset: int, length: int) -> bytes:
    with open(str(path), "rb") as f:
        f.seek(offset)
        return f.read(length)


EXFAT_HEAP = 256          # ClusterHeapOffset, in volume sectors
EXFAT_ROOT_CLUSTER = 4
EXFAT_SERIAL = 0x1234ABCD  # the first format's VolumeSerialNumber


def exfat_serial(formats: int) -> int:
    """The serial of a disk's format number FORMATS (0 is the first). The real
    mkfs.exfat gives each format a new serial; so does the fake, in a way a
    test can name: 1234-ABCD, then 1235-ABCE, 1236-ABCF, ..."""
    return (EXFAT_SERIAL + 0x00010001 * formats) & 0xFFFFFFFF


def exfat_serial_name(formats: int) -> str:
    """exfat_serial as thimsy-session names the drive's folder (XXXX-XXXX)."""
    n = exfat_serial(formats)
    return "%04X-%04X" % (n >> 16, n & 0xFFFF)


def exfat_boot_sector(volume_bytes: int, bpss: int = 9, spcs: int = 3,
                      root_cluster: int = EXFAT_ROOT_CLUSTER,
                      serial: int = EXFAT_SERIAL) -> bytes:
    """An exFAT main boot sector (Microsoft's exFAT specification, 3.1)."""
    b = bytearray(1 << bpss)
    b[0:3] = b"\xeb\x76\x90"
    b[3:11] = b"EXFAT   "
    vol = volume_bytes >> bpss
    heap = EXFAT_HEAP
    clusters = max(0, (vol - heap) >> spcs)
    struct.pack_into("<QQIIIIIIHHBBBB", b, 64, 0, vol, 128, 128, heap, clusters,
                     root_cluster, serial, 0x0100, 0, bpss, spcs, 1, 0x80)
    b[510:512] = b"\x55\xaa"
    return bytes(b)


def exfat_label_entry(label: str) -> bytes:
    e = bytearray(32)
    e[0] = 0x83
    e[1] = len(label)
    enc = label.encode("utf-16-le")
    e[2:2 + len(enc)] = enc
    return bytes(e)


def write_exfat(path: Path, offset: int, volume_bytes: int, label: str, *,
                bpss: int = 9, spcs: int = 3, complete: bool = True,
                serial: int = EXFAT_SERIAL) -> None:
    """A small exFAT at byte OFFSET of PATH: the main and backup boot sectors
    (sectors 0 and 12) and, when complete, the root directory's first entries
    (volume label, allocation bitmap, up-case table)."""
    ss = 1 << bpss
    boot = exfat_boot_sector(volume_bytes, bpss, spcs, serial=serial)
    patch_bytes(path, offset, boot)
    patch_bytes(path, offset + 12 * ss, boot)
    if not complete:
        return
    root = EXFAT_HEAP + ((EXFAT_ROOT_CLUSTER - 2) << spcs)
    entries = (exfat_label_entry(label) if label else bytes([0x03]) + bytes(31))
    entries += bytes([0x81]) + bytes(31) + bytes([0x82]) + bytes(31)
    patch_bytes(path, offset + root * ss, entries.ljust(1 << (bpss + spcs), b"\0"))


def sniff_exfat(path: Path, offset: int) -> Optional[Dict[str, Any]]:
    """The exFAT at byte OFFSET as the fake kernel's "fs" record, or None."""
    boot = read_bytes(path, offset, 512)
    if len(boot) < 512 or boot[3:11] != b"EXFAT   " or boot[510:512] != b"\x55\xaa":
        return None
    heap, = struct.unpack_from("<I", boot, 88)
    root_cluster, = struct.unpack_from("<I", boot, 96)
    bpss, spcs = boot[108], boot[109]
    root = heap + ((root_cluster - 2) << spcs)
    d = read_bytes(path, offset + (root << bpss), 4096)
    label = ""
    seen = set()
    for i in range(0, len(d) - 31, 32):
        if d[i] == 0:
            break
        seen.add(d[i])
        if d[i] == 0x83:
            label = d[i + 2:i + 2 + 2 * d[i + 1]].decode("utf-16-le")
    # Complete: the root directory has its allocation bitmap and up-case table.
    return {"type": "exfat", "label": label, "complete": {0x81, 0x82} <= seen}


def write_fat32(path: Path, offset: int, volume_bytes: int, label: str) -> None:
    """The boot sector Windows' format writes for a FAT32 with 16 KiB clusters, and its copy
    in sector 6 (Microsoft's FAT specification, 3.1 and 3.3)."""
    total, spc, reserved = volume_bytes // 512, 32, 32
    fat = (total // spc * 4 + 511) // 512
    b = bytearray(512)
    b[0:3] = b"\xeb\x58\x90"
    struct.pack_into("<8sHBHBHHBHHHIIIHHIHH", b, 3, b"MSDOS5.0", 512, spc, reserved, 2, 0, 0, 0xF8, 0,
                     63, 255, offset // 512, total, fat, 0, 0, 2, 1, 6)
    struct.pack_into("<BBBI11s8s", b, 64, 0x80, 0, 0x29, EXFAT_SERIAL,
                     label.ljust(11).encode("ascii"), b"FAT32   ")
    b[510:512] = b"\x55\xaa"
    patch_bytes(path, offset, bytes(b))
    patch_bytes(path, offset + 6 * 512, bytes(b))


def write_ext4(path: Path, offset: int, volume_bytes: int, label: str, group: int = 0) -> None:
    """An ext4 superblock (4 KiB blocks) 1024 bytes after OFFSET: the first one, or with GROUP
    the copy that block group GROUP keeps."""
    b = bytearray(1024)
    blocks = volume_bytes // 4096
    struct.pack_into("<IIIIIIIIII", b, 0, blocks // 4, blocks, 0, blocks, blocks // 4, 0, 2, 2, 32768, 32768)
    struct.pack_into("<HHH", b, 56, 0xEF53, 1, 1)
    struct.pack_into("<IHHIHH", b, 76, 1, 0, 0, 11, 256, group)
    struct.pack_into("<16s16s", b, 104, uuid.uuid4().bytes, label.encode("utf-8"))
    patch_bytes(path, offset + 1024, bytes(b))


def ext4_bytes(path: Path, offset: int) -> int:
    """The length of the ext4 at byte OFFSET, by its superblock (4 KiB blocks)."""
    return struct.unpack("<I", read_bytes(path, offset + 1024 + 4, 4))[0] * 4096


def sniff_fs(path: Path, offset: int) -> Optional[Dict[str, Any]]:
    """The filesystem at byte OFFSET as the fake kernel's "fs" record, by the names blkid looks
    for (not by the fields D60firstboot reads), or None."""
    exfat = sniff_exfat(path, offset)
    if exfat:
        return exfat
    b = read_bytes(path, offset, 2048)
    if b[82:90] == b"FAT32   " and b[510:512] == b"\x55\xaa":
        return {"type": "vfat", "label": b[71:82].decode("ascii").rstrip(), "complete": True}
    if b[1080:1082] == b"\x53\xef" and b[1114:1116] == bytes(2):
        return {"type": "ext4", "label": b[1144:1160].rstrip(b"\0").decode("utf-8"), "complete": True}
    return None


# --- tools ------------------------------------------------------------------------

class PowerCut(SystemExit):
    pass


def root_dir() -> Path:
    return Path(os.environ.get("THIMSY_ROOT") or "/")


def log_call(tool: str, args: List[str], note: str = "") -> None:
    """One line per call: TOOL, NOTE, ARGS... separated by tabs (the sh fakes
    in test_rcs.py write the same)."""
    path = os.environ.get("THIMSY_FAKE_LOG")
    if not path:
        return
    with open(path, "a", encoding="utf-8", newline="\n") as f:
        f.write("\t".join([tool, note] + args) + "\n")


def cut_point(step: str) -> Optional[str]:
    spec = os.environ.get("THIMSY_FAKE_POWERCUT", "")
    if ":" not in spec:
        return None
    want, mode = spec.split(":", 1)
    return mode if want == step else None


def power_cut() -> None:
    (root_dir() / ".powercut").write_text("cut\n", encoding="utf-8")
    raise PowerCut(1)


def dev_name(path: str) -> str:
    return Path(path).name


def node(path: str) -> Dict[str, Any]:
    return json.loads(Path(path).read_text(encoding="utf-8"))


def sfdisk(args: List[str]) -> int:
    root = root_dir()
    force = "--force" in args
    args = [a for a in args if a not in ("--force", "--no-tell-kernel", "--wipe-partitions", "never")]
    if args[:1] == ["--dump"] and len(args) == 2:
        d = load_disk(root, dev_name(args[1]))
        out = ["label: gpt", "label-id: %s" % d.get("disk_id", DISK_ID).upper(),
               f"device: {args[1]}", "unit: sectors", f"first-lba: {d['first_lba']}",
               f"last-lba: {d['last_lba']}", f"sector-size: {d['sector_size']}", ""]
        for key in sorted(d["parts"], key=int):
            p = d["parts"][key]
            dev = args[1][: -len(d["name"])] + part_name(d["name"], int(key))
            line = (f"{dev} : start={p['start']:>12}, size={p['size']:>12}, "
                    f"type={p['type']}, uuid={p['uuid'].upper()}")
            if p.get("name"):
                line += f', name="{p["name"]}"'
            if p.get("attrs"):
                line += f', attrs="{p["attrs"]}"'
            out.append(line)
        # Bytes: a text stream would write CRLF on Windows.
        sys.stdout.buffer.write(("\n".join(out) + "\n").encode("utf-8"))
        return 0
    if args[:2] == ["--relocate", "gpt-bak-std"] and len(args) == 3:
        disk = dev_name(args[2])
        mode = cut_point("relocate")
        d = load_disk(root, disk)
        if mode != "before":
            d["last_lba"] = d["size_sectors"] - 34
            save_disk(root, d)
        if mode:
            power_cut()
        return 0
    if (args[:1] == ["--disk-id"] and len(args) == 3
            or args[:1] == ["--part-uuid"] and len(args) == 4):
        disk = dev_name(args[1])
        d = load_disk(root, disk)
        if args[0] == "--part-uuid" and args[2] not in d["parts"]:
            sys.stderr.write("sfdisk: no such partition\n")
            return 1
        try:
            new = str(uuid.UUID(args[-1]))
        except ValueError:
            sys.stderr.write("sfdisk: failed to parse UUID\n")
            return 1
        mode = cut_point("guid")
        if mode != "before":
            if args[0] == "--disk-id":
                d["disk_id"] = new
            else:
                d["parts"][args[2]]["uuid"] = new
            save_disk(root, d)
        # The kernel's random source gives a new GUID on every read.
        src = root / "proc" / "sys" / "kernel" / "random" / "uuid"
        if src.exists():
            write_lf(src, str(uuid.uuid4()) + "\n")
        if mode:
            power_cut()
        return 0
    if args[:1] == ["--part-type"] and len(args) == 4:
        disk = dev_name(args[1])
        d = load_disk(root, disk)
        if args[2] not in d["parts"]:
            sys.stderr.write("sfdisk: no such partition\n")
            return 1
        mode = cut_point("retire" if d["parts"][args[2]].get("name") == "info" else "retype")
        if mode != "before":
            d["parts"][args[2]]["type"] = args[3].upper()
            save_disk(root, d)
        if mode:
            power_cut()
        return 0
    if args[:1] == ["-N"] and len(args) == 3:
        n = args[1]
        disk = dev_name(args[2])
        if not force:
            sys.stderr.write("This disk is currently in use - use --force\n")
            return 1
        line = sys.stdin.read().strip()
        fields: Dict[str, str] = {}
        for f in line.split(","):
            k, _, v = f.strip().partition("=")
            fields[k.strip()] = v.strip().strip('"')
        d = load_disk(root, disk)
        if set(fields) == {"size"}:
            # An entry that is there gets a new size and keeps the rest.
            p = d["parts"][n]
            size = int(fields["size"])
            if any(k != n and p["start"] < q["start"] + q["size"] and q["start"] < p["start"] + size
                   for k, q in d["parts"].items()) or p["start"] + size - 1 > d["last_lba"]:
                sys.stderr.write("sfdisk: no room for that size\n")
                return 1
            if "sfdisk-grow" in os.environ.get("THIMSY_FAKE_FAIL", "").split():
                return 1
            mode = cut_point("grow")
            if mode != "before":
                p["size"] = size
                save_disk(root, d)
            if mode:
                power_cut()
            return 0
        start = int(fields["start"])
        if start < d["first_lba"] or start > d["last_lba"]:
            sys.stderr.write("sfdisk: start out of range\n")
            return 1
        for key, p in d["parts"].items():
            if key != n and p["start"] <= start < p["start"] + p["size"]:
                sys.stderr.write("sfdisk: overlaps partition %s\n" % key)
                return 1
        grain = 1048576 // d["sector_size"]
        end = (d["last_lba"] + 1) // grain * grain
        size = int(fields["size"]) if fields.get("size") else end - start
        mode = cut_point("create")
        if mode != "before":
            img = image_path(root, disk)
            fs = sniff_fs(img, start * d["sector_size"]) if img.exists() else None
            d["parts"][n] = {"start": start, "size": size,
                             "type": fields.get("type", "").upper(),
                             "uuid": "c0ffee00-0000-4000-8000-%012d" % int(n),
                             "name": fields.get("name", ""), "fs": fs}
            save_disk(root, d)
        if mode:
            power_cut()
        return 0
    sys.stderr.write("fake sfdisk: unsupported arguments %r\n" % (args,))
    return 2


def partx(args: List[str]) -> int:
    """partx --add --nr N DISK, or --update for one the kernel has. THIMSY_FAKE_FAIL=partx: the
    kernel refuses to add one; =partx-update: to give one its new size."""
    if args[:2] == ["--update", "--nr"] and len(args) == 4:
        if "partx-update" in os.environ.get("THIMSY_FAKE_FAIL", "").split():
            sys.stderr.write("partx: %s: error updating partition %s\n" % (args[3], args[2]))
            return 1
        mode = cut_point("update")
        if mode != "before":
            blkpg_resize(root_dir(), dev_name(args[3]), int(args[2]))
        if mode:
            power_cut()
        return 0
    if args[:2] != ["--add", "--nr"] or len(args) != 4:
        sys.stderr.write("fake partx: unsupported arguments %r\n" % (args,))
        return 2
    n, disk = int(args[2]), dev_name(args[3])
    # As the real one: nothing to add, no error.
    if str(n) not in load_disk(root_dir(), disk)["parts"]:
        return 0
    if "partx" in os.environ.get("THIMSY_FAKE_FAIL", "").split() or not blkpg_add(root_dir(), disk, n):
        sys.stderr.write("partx: %s: error adding partition %d\n" % (args[3], n))
        return 1
    return 0


def mkfs_exfat(args: List[str]) -> int:
    root = root_dir()
    label = ""
    if "-L" in args:
        label = args[args.index("-L") + 1]
    target = args[-1]
    info = node(target)
    d = load_disk(root, info["disk"])
    mode = cut_point("mkfs")
    p = d["parts"][str(info["n"])]
    img = image_path(root, info["disk"])
    if mode in ("torn", None, "after") and img.exists():
        ss = d["sector_size"]
        # A new serial at each format of this disk, as the real tool gives.
        formats = d.get("exfat_formats", 0)
        d["exfat_formats"] = formats + 1
        write_exfat(img, p["start"] * ss, p["size"] * ss, label,
                    bpss=ss.bit_length() - 1, spcs=3 if ss == 512 else 0,
                    complete=mode != "torn", serial=exfat_serial(formats))
    if mode == "torn":
        p["fs"] = {"type": "exfat", "label": label, "complete": False}
        save_disk(root, d)
    elif mode != "before":
        p["fs"] = {"type": "exfat", "label": label, "complete": True}
        save_disk(root, d)
    if mode:
        power_cut()
    return 0


def resize2fs(args: List[str]) -> int:
    """resize2fs PARTITION: its ext4 as long as the kernel's partition. THIMSY_FAKE_FAIL=resize2fs."""
    if len(args) != 1:
        sys.stderr.write("fake resize2fs: unsupported arguments %r\n" % (args,))
        return 2
    if "resize2fs" in os.environ.get("THIMSY_FAKE_FAIL", "").split():
        return 1
    root = root_dir()
    info = node(args[0])
    d = load_disk(root, info["disk"])
    img = image_path(root, info["disk"])
    offset = d["parts"][str(info["n"])]["start"] * d["sector_size"]
    size = int((root / "sys/class/block" / dev_name(args[0]) / "size").read_text(encoding="utf-8")) * 512
    old = ext4_bytes(img, offset)
    mode = cut_point("resize")
    if mode == "torn":
        size = old + (size - old) // 2
    if mode != "before":
        patch_bytes(img, offset + 1024 + 4, struct.pack("<I", size // 4096))
    if mode:
        power_cut()
    return 0


def readfile(args: List[str]) -> int:
    """thimsy-readfile [--max BYTES] FILE, as libthimsy/tools/thimsy-readfile.cpp: the file's
    bytes on stdout when FILE is a regular file of at most BYTES (1 MiB by default); a link is
    not followed and a FIFO is not waited on. Exit 1 for anything else (quiet when the name is
    missing), 64 for a usage error. Not logged: it reads, and the init scripts call it often."""
    limit = 1 << 20
    if len(args) == 3 and args[0] == "--max" and args[1].isdigit():
        limit = int(args[1])
        args = args[2:]
    if len(args) != 1 or args[0].startswith("-"):
        sys.stderr.write("usage: thimsy-readfile [--max BYTES] FILE\n")
        return 64
    path = args[0]
    flags = os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_NONBLOCK", 0)
    try:
        fd = os.open(path, flags)
    except FileNotFoundError:
        return 1
    except OSError as e:
        sys.stderr.write("thimsy-readfile: %s: %s\n" % (path, e.strerror))
        return 1
    try:
        st = os.fstat(fd)
        if not stat.S_ISREG(st.st_mode):
            sys.stderr.write("thimsy-readfile: %s: is not a regular file\n" % path)
            return 1
        if st.st_size > limit:
            sys.stderr.write("thimsy-readfile: %s: is over %d bytes\n" % (path, limit))
            return 1
        data = b""
        while True:
            chunk = os.read(fd, 65536)
            if not chunk:
                break
            data += chunk
            if len(data) > limit:
                sys.stderr.write("thimsy-readfile: %s: is over %d bytes\n" % (path, limit))
                return 1
    finally:
        os.close(fd)
    sys.stdout.buffer.write(data)
    return 0


TOOLS = {
    "sfdisk": sfdisk,
    "partx": partx,
    "mkfs.exfat": mkfs_exfat,
    "resize2fs": resize2fs,
    "thimsy-readfile": readfile,
}

# Tools that only read: not logged, and a power cut does not stop them (nothing they do reaches a disk).
QUIET = {"thimsy-readfile"}


def main(argv: List[str]) -> int:
    tool, args = argv[0], argv[1:]
    if tool in QUIET:
        return TOOLS[tool](args)
    if (root_dir() / ".powercut").exists():
        log_call(tool, args, "no power")
        return 1
    log_call(tool, args)
    fn = TOOLS[tool]
    try:
        return fn(args)
    except PowerCut:
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
