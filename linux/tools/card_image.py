#!/usr/bin/env python3
"""The per-device parts of a Thimsy card that genimage does not make itself.

    card_image.py cfg CFG --release VERSION --device ID [--bundle CONF] -o OUT
    card_image.py info --cfg CFG --release VERSION --device ID [--model TEXT]
                       [--epoch SECONDS] [--readme TEMPLATE] -o OUT
    card_image.py blank CARD
    card_image.py start --pictures DIR --init FILE --device-json FILE --layout NAME -o DIR

cfg (OA-9; post-image.d/30-genimage.sh): the board's genimage.cfg with the
device's pinned GPT GUIDs added, disk-uuid in the hdimage section and
partition-uuid in every partition that is in the table. The GUIDs are
gpt_check.pinned_guid()'s, name-based from the release and the device, so a
rebuild is byte-identical. A board cfg that already sets one is refused: the
values belong to the release and the device, not to the board. The output
is read back and checked by gpt_check.check_genimage(). With --bundle (a system
whose programs are on the games drive; linux/docs/programs.md 2) it also gets the
guard and the bundle, guard.img and bundle.img, as raw regions behind the table's
entries, and the image's size grows to 1 MiB behind the bundle.

info (OA-2; post-image.d/28-info.sh): entry 5's filesystem, a FAT as large as
the cfg's info partition (FAT16 from 16 MiB: RK3566's 64 MiB; FAT12 below:
QEMU's 1 MiB), labelled THIMSY-INFO, made whole by docs/linux/info-fat.md:
README.TXT (board/common/card-info/README.txt with @MODEL@, @VERSION@ and
@DEVICE@ filled in, CRLF line ends) and an empty firmware/ folder, hidden and
system. The image genimage writes carries no firmware: the installer writes
the device's firmware and firmware.json into the same FAT by the same spec
(its fatpack.rs), and tests/fixtures/fwpack/ holds both writers to the same
bytes. Android's vold mounts it, so a freshly written card is not offered
for set-up (formatting) before Linux's first boot. Every value comes from the
arguments: the volume serial is name-based like the GUIDs, the times are the
epoch's (SOURCE_DATE_EPOCH, clamped to FAT's 1980 to 2107), so the same
arguments give the same bytes. make_fat, make_info_fat and firmware_json are
the spec's writer for other callers (the fixture's test, catalog.py).

blank (post-image.d/30-genimage.sh): writes the update record that says "no
update" to its two places on a written card image (gpt_check.make_record;
linux/docs/update.md).

start (rk3566's post-image.d/25-boot-img.sh): the folder a device's start system
is packed from: /init, the pictures, the folders it mounts on, and start.conf
with the device's id, the card layout's name and how its panel is turned.

Exit codes: 0 written; 1 refused (the cfg or the README does not fit); 2 usage.
Python 3.8+, standard library only.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import struct
import sys
import time
import uuid
from typing import Any, Dict, List, NamedTuple, Optional, Sequence

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import gpt_check  # noqa: E402

DEFAULT_README = os.path.join(os.path.dirname(HERE), "board", "common", "card-info",
                              "README.txt")
INFO_LABEL = "THIMSY-INFO"
SECTOR = 512
ROOT_ENTRIES = 512          # 32 sectors, as mkfs.fat makes on a disk
RESERVED_SECTORS = 1
NUM_FATS = 2
MEDIA = 0xF8


class Refused(Exception):
    pass


# --------------------------------------------------------------------------
# cfg: the pinned GUIDs


def pin_cfg(text: str, release: str, device: str) -> str:
    images, problems = gpt_check.genimage_layout(text)
    if problems:
        raise Refused("; ".join(problems))
    if len(images) != 1:
        raise Refused("the cfg defines %d hdimage images; a card has one" % len(images))
    im = images[0]
    if "disk-uuid" in im["hdimage"]:
        raise Refused("the cfg sets disk-uuid by hand; it is pinned per device")
    names = []
    for p in im["partitions"]:
        if not p["in_table"]:
            continue
        if "partition-uuid" in p["raw"]:
            raise Refused("partition %r sets partition-uuid by hand; it is pinned per device"
                          % p["name"])
        names.append(p["name"])
    want = gpt_check.pinned_guids(release, device, names)
    lines = text.split("\n")
    out: List[str] = []
    hd = re.compile(r"^(\s*)hdimage\s*\{\s*$")
    part = re.compile(r"^(\s*)partition\s+([^\s{]+)\s*\{\s*$")
    done_disk = False
    done_parts = set()
    for line in lines:
        out.append(line)
        m = hd.match(line)
        if m:
            if done_disk:
                raise Refused("two hdimage sections")
            out.append('%s\tdisk-uuid = "%s"' % (m.group(1), want["disk"]))
            done_disk = True
            continue
        m = part.match(line)
        if m and m.group(2) in want and m.group(2) != "disk":
            out.append('%s\tpartition-uuid = "%s"' % (m.group(1), want[m.group(2)]))
            done_parts.add(m.group(2))
    if not done_disk:
        raise Refused("no 'hdimage {' line to put disk-uuid in")
    missing = [n for n in names if n not in done_parts]
    if missing:
        raise Refused("no 'partition NAME {' line for %s" % ", ".join(missing))
    return "\n".join(out)


def add_bundle(text: str, bundle: Dict[str, Any]) -> str:
    images, problems = gpt_check.genimage_layout(text)
    if problems or len(images) != 1:
        raise Refused("; ".join(problems) or "a card has one hdimage")
    mib = gpt_check.MIB
    ends = [p["offset"] + p["size"] for p in images[0]["partitions"] if p["in_table"]]
    guard = max(ends) + gpt_check.GAMES_GAP_MIB * mib
    start, size = bundle["bundle.start"] * 512, bundle["bundle.size"]
    grown, n = re.subn(r"^(\s*size\s*=\s*)\S+$",
                       lambda m: "%s%dM" % (m.group(1), (start + size) // mib + gpt_check.IMAGE_TAIL_MIB),
                       text, count=1, flags=re.M)
    head, brace, tail = grown.rstrip().rpartition("}")
    if n != 1 or not brace or tail:
        raise Refused("the cfg has no size of the image in front, or does not end with it")
    raw = "".join('\n\tpartition %s {\n\t\tin-partition-table = "false"\n\t\timage = "%s.img"\n'
                  "\t\toffset = %dK\n\t\tsize = %dK\n\t}\n" % (name, name, at // 1024, length // 1024)
                  for name, at, length in (("guard", guard, gpt_check.GUARD_SIZE), ("bundle", start, size)))
    return head + raw + "}\n"


def cmd_cfg(args: argparse.Namespace) -> int:
    with open(args.cfg, encoding="utf-8") as f:
        text = f.read()
    pinned = pin_cfg(text, args.release, args.device)
    bundle = gpt_check.read_bundle_conf(args.bundle) if args.bundle else None
    if bundle is not None:
        pinned = add_bundle(pinned, bundle)
    tmp = args.out + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        f.write(pinned)
    rep = gpt_check.check_genimage(tmp, family=args.family, release=args.release,
                                   device=args.device, bundle=bundle)
    if not rep.ok:
        os.unlink(tmp)
        raise Refused("the pinned cfg fails gpt_check: " + "; ".join(rep.errors))
    os.replace(tmp, args.out)
    return 0


# --------------------------------------------------------------------------
# info: the info FAT, by docs/linux/info-fat.md (the installer's fatpack.rs is the other
# writer; both make the same bytes from the same inputs, tests/fixtures/fwpack/)


FAT_FIRST = 315532800       # 1980-01-01T00:00:00Z
FAT_LAST = 4354819198       # 2107-12-31T23:59:58Z
FAT16_FROM = 16 * 1024 * 1024   # FAT16 from this size, FAT12 below
SECTORS_PER_TRACK = 32
HEADS = 64
FAT12_CLUSTERS = (16, 4085 - 17)       # well inside FAT12, away from the FAT16 boundary
FAT16_CLUSTERS = (4085 + 16, 32768)    # well inside FAT16, at most 32,768
MAX_SECTORS_PER_CLUSTER = 128

ATTR_READ_ONLY = 0x01
ATTR_HIDDEN = 0x02
ATTR_SYSTEM = 0x04
ATTR_VOLUME = 0x08
ATTR_DIR = 0x10
ATTR_ARCHIVE = 0x20
ATTR_LFN = 0x0F
SHORT_EXTRA = "!#$%&'()-@^_`{}~"   # 8.3 characters besides A-Z and 0-9
FAT_REFUSED = '"*:<>?\\|'
DOT = b".          "
DOTDOT = b"..         "
# Where a long-name entry keeps its 13 UTF-16 units.
LFN_OFFSETS = (1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30)

README_NAME = "README.TXT"
FIRMWARE_DIR = "firmware"
FIRMWARE_JSON = "firmware.json"
HIDDEN_SYSTEM = ATTR_HIDDEN | ATTR_SYSTEM
FIRMWARE_JSON_FORMAT = 1


class Geometry(NamedTuple):
    fat16: bool
    total_sectors: int
    sectors_per_cluster: int
    fat_sectors: int
    root_sectors: int
    clusters: int

    @property
    def cluster_bytes(self) -> int:
        return self.sectors_per_cluster * SECTOR

    @property
    def data_offset(self) -> int:
        return (RESERVED_SECTORS + NUM_FATS * self.fat_sectors + self.root_sectors) * SECTOR


class FatFile(NamedTuple):
    """A file of the volume: its /-separated path, its bytes and the attributes added to
    the archive attribute. size stands in for len(data) when only fat_plan is asked."""
    path: str
    data: bytes = b""
    attr: int = 0
    size: Optional[int] = None

    @property
    def length(self) -> int:
        return len(self.data) if self.size is None else self.size


class FatDir(NamedTuple):
    """A folder made even when nothing is in it, with attributes added to the directory
    attribute."""
    path: str
    attr: int = 0


def fat_datetime(epoch: int) -> "tuple[int, int]":
    """FAT's (date, time) for an epoch, UTC, clamped to FAT's range."""
    t = time.gmtime(min(max(int(epoch), FAT_FIRST), FAT_LAST))
    date = ((t.tm_year - 1980) << 9) | (t.tm_mon << 5) | t.tm_mday
    tod = (t.tm_hour << 11) | (t.tm_min << 5) | (t.tm_sec // 2)
    return date, tod


def volume_serial(release: str, device: str) -> int:
    g = uuid.UUID(gpt_check.pinned_guid(release, device, "fat:info"))
    serial = struct.unpack("<I", g.bytes[:4])[0]
    return serial or 1   # 0000-0000 is no id (thimsy-session, plan 7.3)


def fat_geometry(size: int) -> Geometry:
    """The volume's shape (info-fat.md 2): FAT16 from 16 MiB, FAT12 below; the smallest
    power-of-two cluster, one sector to 128, that gives a FAT12 of 16 to 4,068 clusters or a
    FAT16 of 4,101 to 32,768; each FAT the fewest sectors that hold every cluster's entry."""
    if size % SECTOR:
        raise Refused("the info partition is not a whole number of sectors")
    total = size // SECTOR
    if total > 0xFFFFFFFF or total < 64:
        raise Refused("an info partition of %d bytes is not supported" % size)
    fat16 = size >= FAT16_FROM
    root_secs = ROOT_ENTRIES * 32 // SECTOR
    low, high = FAT16_CLUSTERS if fat16 else FAT12_CLUSTERS
    spc = 1
    while spc <= MAX_SECTORS_PER_CLUSTER:
        fat_secs = 1
        while True:
            used = RESERVED_SECTORS + NUM_FATS * fat_secs + root_secs
            if used >= total:
                clusters = 0
                break
            clusters = (total - used) // spc
            need = (clusters + 2) * 2 if fat16 else ((clusters + 2) * 3 + 1) // 2
            if (need + SECTOR - 1) // SECTOR <= fat_secs:
                break
            fat_secs += 1
        if low <= clusters <= high:
            return Geometry(fat16, total, spc, fat_secs, root_secs, clusters)
        spc *= 2
    raise Refused("an info partition of %d bytes has no clear FAT12 or FAT16 cluster size" % size)


def _is_short_char(c: str) -> bool:
    return "A" <= c <= "Z" or "0" <= c <= "9" or c in SHORT_EXTRA


def exact_short(name: str) -> Optional[bytes]:
    """name as its own 8.3 short name, when it is one: upper case, one dot at most, a base
    of 1 to 8 and an extension of 1 to 3 of the 8.3 characters."""
    if name.startswith("."):
        return None
    if "." in name:
        base, ext = name.split(".", 1)
        if not ext or "." in ext:
            return None
    else:
        base, ext = name, ""
    if not base or len(base.encode("utf-8")) > 8 or len(ext.encode("utf-8")) > 3:
        return None
    if not all(_is_short_char(c) for c in base + ext):
        return None
    return (base.ljust(8) + ext.ljust(3)).encode("ascii")


def _short_chars(s: str) -> str:
    out = []
    for c in s:
        if c in " .":
            continue
        u = c.upper() if "a" <= c <= "z" else c
        out.append(u if _is_short_char(u) else "_")
    return "".join(out)


def generated_short(name: str, used: set) -> bytes:
    """The first BASE~N.EXT not in used (and adds it): the name's characters before its last
    dot (a dot at the start does not count), upper-cased, spaces and dots dropped, others
    not in 8.3 as _, cut to leave room for ~N; the first three of the extension's."""
    i = name.rfind(".")
    stem, ext = (name[:i], name[i + 1:]) if i > 0 else (name, "")
    base = _short_chars(stem) or "_"
    ext3 = _short_chars(ext)[:3]
    n = 1
    while True:
        tail = "~%d" % n
        b = base[:8 - len(tail)] + tail
        out = (b.ljust(8) + ext3.ljust(3)).encode("ascii")
        if out not in used:
            used.add(out)
            return out
        n += 1


def short_checksum(short: bytes) -> int:
    s = 0
    for c in short:
        s = (((s & 1) << 7) + (s >> 1) + c) & 0xFF
    return s


def long_entries(name: str, checksum: int) -> List[bytes]:
    """The long-name entries of name, in the order they are written: the last piece first."""
    raw = name.encode("utf-16-le")
    units = list(struct.unpack("<%dH" % (len(raw) // 2), raw))
    n = (len(units) + 12) // 13
    if len(units) % 13:
        units.append(0)
        while len(units) % 13:
            units.append(0xFFFF)
    out = []
    for i in reversed(range(n)):
        e = bytearray(32)
        e[0] = (i + 1) | (0x40 if i == n - 1 else 0)
        e[11] = ATTR_LFN
        e[13] = checksum
        for off, u in zip(LFN_OFFSETS, units[i * 13:i * 13 + 13]):
            struct.pack_into("<H", e, off, u)
        out.append(bytes(e))
    return out


def label11(label: str) -> bytes:
    if not label or len(label) > 11 or not all(_is_short_char(c) or c == " " for c in label):
        raise Refused("%r is not a FAT volume label" % label)
    return label.encode("ascii").ljust(11)


class _Item:
    __slots__ = ("name", "attr", "data", "length", "children", "short", "long", "first",
                 "clusters")

    def __init__(self, name: str, attr: int, data: Optional[bytes], length: int) -> None:
        self.name = name
        self.attr = attr
        self.data = data            # None: a folder
        self.length = length
        self.children: List[int] = []
        self.short = b" " * 11
        self.long = False
        self.first = 0
        self.clusters = 0


ROOT = 0


def _bad_path(path: str, why: str) -> Refused:
    return Refused("%r can't go in the info partition: %s" % (path, why))


def _split(path: str) -> List[str]:
    parts = path.split("/")
    for p in parts:
        if p in ("", ".", ".."):
            raise _bad_path(path, "it isn't a plain relative path")
        if len(p.encode("utf-16-le")) // 2 > 255:
            raise _bad_path(path, "a name is longer than 255 characters")
        if any(ord(c) < 0x20 or c in FAT_REFUSED for c in p) or p.endswith(" ") or p.endswith("."):
            raise _bad_path(path, "a name has a character FAT refuses")
    return parts


def _long_count(it: _Item) -> int:
    return (len(it.name.encode("utf-16-le")) // 2 + 12) // 13 if it.long else 0


def _entry_count(items: List[_Item], d: int) -> int:
    own = 1 if d == ROOT else 2
    return own + sum(1 + _long_count(items[c]) for c in items[d].children)


def _folder(items: List[_Item], parts: List[str], path: str) -> int:
    at = ROOT
    for p in parts:
        up = p.upper()
        found = next((c for c in items[at].children if items[c].name.upper() == up), None)
        if found is not None:
            if items[found].data is None and items[found].name == p:
                at = found
                continue
            raise _bad_path(path, "it clashes with another name")
        items.append(_Item(p, ATTR_DIR, None, 0))
        items[at].children.append(len(items) - 1)
        at = len(items) - 1
    return at


def _lay_out(geo: Geometry, files: Sequence[FatFile], dirs: Sequence[FatDir]) -> List[_Item]:
    """The tree, its names and its clusters (info-fat.md 4 to 6)."""
    items = [_Item("", ATTR_DIR, None, 0)]
    for d in dirs:
        i = _folder(items, _split(d.path), d.path)
        items[i].attr |= d.attr
    for f in files:
        parts = _split(f.path)
        d = _folder(items, parts[:-1], f.path)
        up = parts[-1].upper()
        if any(items[c].name.upper() == up for c in items[d].children):
            raise _bad_path(f.path, "it clashes with another name")
        if f.length > 0xFFFFFFFF:
            raise _bad_path(f.path, "it is 4 GiB or larger")
        items.append(_Item(parts[-1], ATTR_ARCHIVE | f.attr, f.data, f.length))
        items[d].children.append(len(items) - 1)
    # Each folder's names in UTF-8 byte order, and their short names.
    for it in items:
        if it.data is not None:
            continue
        it.children.sort(key=lambda c: items[c].name.encode("utf-8"))
        used: set = set()
        for c in it.children:
            s = exact_short(items[c].name)
            if s is not None:
                items[c].short = s
                used.add(s)
        for c in it.children:
            if exact_short(items[c].name) is None:
                items[c].short = generated_short(items[c].name, used)
                items[c].long = True
    if _entry_count(items, ROOT) > ROOT_ENTRIES:
        raise Refused("the info partition is full: too many names in the top folder")
    # Clusters from 2, in a pre-order walk, each file and folder in one run.
    cb = geo.cluster_bytes
    nxt = 2
    stack = list(reversed(items[ROOT].children))
    while stack:
        i = stack.pop()
        it = items[i]
        if it.data is not None:
            n = (it.length + cb - 1) // cb
        else:
            n = max(1, (_entry_count(items, i) * 32 + cb - 1) // cb)
        if n:
            it.first = nxt
            it.clusters = n
            nxt += n
        if it.data is None:
            stack.extend(reversed(it.children))
    if nxt - 2 > geo.clusters:
        raise Refused("the info partition is full: it needs %d clusters of %d bytes and has %d"
                      % (nxt - 2, cb, geo.clusters))
    return items


def fat_plan(size: int, files: Sequence[FatFile], dirs: Sequence[FatDir] = ()) -> "tuple[int, int]":
    """(clusters used, clusters) of the volume make_fat would make; refuses as it would."""
    geo = fat_geometry(size)
    items = _lay_out(geo, files, dirs)
    return sum(it.clusters for it in items), geo.clusters


def dir_entry(name11: bytes, attr: int, cluster: int, size: int, date: int, tod: int) -> bytes:
    assert len(name11) == 11
    return struct.pack("<11sBBBHHHHHHHI", name11, attr, 0, 0, tod, date, date, 0,
                       tod, date, cluster, size)


def make_fat(size: int, *, hidden_sectors: int, serial: int, epoch: int, label: str,
             files: Sequence[FatFile], dirs: Sequence[FatDir] = ()) -> bytes:
    """The whole volume (info-fat.md): the same inputs give the same bytes."""
    for f in files:
        if f.size is not None and f.size != len(f.data):
            raise Refused("%s: %d bytes given for a file of %d" % (f.path, len(f.data), f.size))
    if not 0 <= hidden_sectors <= 0xFFFFFFFF:
        raise Refused("the info partition lies too far into the card")
    geo = fat_geometry(size)
    items = _lay_out(geo, files, dirs)
    lab = label11(label)
    date, tod = fat_datetime(epoch)
    img = bytearray(size)

    # Boot sector and BPB (the FAT12/16 layout).
    bs = bytearray(SECTOR)
    bs[0:3] = b"\xeb\x3c\x90"
    bs[3:11] = b"MSWIN4.1"
    small, large = (geo.total_sectors, 0) if geo.total_sectors < 0x10000 else (0, geo.total_sectors)
    struct.pack_into("<HBHBHHBHHHII", bs, 11, SECTOR, geo.sectors_per_cluster, RESERVED_SECTORS,
                     NUM_FATS, ROOT_ENTRIES, small, MEDIA, geo.fat_sectors, SECTORS_PER_TRACK,
                     HEADS, hidden_sectors, large)
    struct.pack_into("<BBBI11s8s", bs, 36, 0x80, 0, 0x29, serial, lab,
                     b"FAT16   " if geo.fat16 else b"FAT12   ")
    bs[62:65] = b"\xf4\xeb\xfd"   # not bootable: hlt; jmp $-1
    bs[510:512] = b"\x55\xaa"
    img[0:SECTOR] = bs

    # The FATs: the media and end marks, then each file's and folder's chain.
    eoc = 0xFFFF if geo.fat16 else 0xFFF
    entries = [0] * (geo.clusters + 2)
    entries[0] = (0xFF00 if geo.fat16 else 0xF00) | MEDIA
    entries[1] = eoc
    for it in items:
        for k in range(it.clusters):
            c = it.first + k
            entries[c] = c + 1 if k + 1 < it.clusters else eoc
    fat = bytearray(geo.fat_sectors * SECTOR)
    if geo.fat16:
        struct.pack_into("<%dH" % len(entries), fat, 0, *entries)
    else:
        for c, v in enumerate(entries):
            off = c * 3 // 2
            if c % 2 == 0:
                fat[off] = v & 0xFF
                fat[off + 1] = (fat[off + 1] & 0xF0) | (v >> 8)
            else:
                fat[off] = (fat[off] & 0x0F) | ((v & 0x0F) << 4)
                fat[off + 1] = v >> 4
    for k in range(NUM_FATS):
        at = (RESERVED_SECTORS + k * geo.fat_sectors) * SECTOR
        img[at:at + len(fat)] = fat

    # The folders and the files.
    cb = geo.cluster_bytes

    def cluster_at(c: int) -> int:
        return geo.data_offset + (c - 2) * cb

    def entries_of(d: int, parent_first: int) -> List[bytes]:
        out = []
        if d == ROOT:
            out.append(dir_entry(lab, ATTR_VOLUME, 0, 0, date, tod))
        else:
            out.append(dir_entry(DOT, ATTR_DIR, items[d].first, 0, date, tod))
            out.append(dir_entry(DOTDOT, ATTR_DIR, parent_first, 0, date, tod))
        for c in items[d].children:
            it = items[c]
            if it.long:
                out.extend(long_entries(it.name, short_checksum(it.short)))
            out.append(dir_entry(it.short, it.attr, it.first, it.length, date, tod))
        return out

    root_at = (RESERVED_SECTORS + NUM_FATS * geo.fat_sectors) * SECTOR
    blob = b"".join(entries_of(ROOT, 0))
    img[root_at:root_at + len(blob)] = blob
    stack = [(c, 0) for c in items[ROOT].children]   # "..": 0 when the parent is the top folder
    while stack:
        i, parent_first = stack.pop()
        it = items[i]
        if it.data is not None:
            if it.clusters:
                at = cluster_at(it.first)
                img[at:at + len(it.data)] = it.data
        else:
            blob = b"".join(entries_of(i, parent_first))
            at = cluster_at(it.first)
            img[at:at + len(blob)] = blob
            stack.extend((c, it.first) for c in it.children)
    return bytes(img)


def info_tree(readme: bytes, firmware: Optional[Sequence["tuple[str, bytes]"]] = None,
              manifest: Optional[bytes] = None) -> "tuple[List[FatFile], List[FatDir]]":
    """The info volume's files (info-fat.md 7): README.TXT, the hidden and system firmware/
    folder (empty without firmware), and with firmware each file under firmware/ and
    firmware.json, hidden and system. A link_to entry comes here as its own path with its
    target's bytes: FAT has no links."""
    files = [FatFile(README_NAME, readme, 0)]
    if firmware is not None:
        if manifest is None:
            raise Refused("firmware without firmware.json")
        for path, data in firmware:
            files.append(FatFile(FIRMWARE_DIR + "/" + path, data, 0))
        files.append(FatFile(FIRMWARE_JSON, manifest, HIDDEN_SYSTEM))
    return files, [FatDir(FIRMWARE_DIR, HIDDEN_SYSTEM)]


def make_info_fat(size: int, *, hidden_sectors: int, serial: int, epoch: int, readme: bytes,
                  firmware: Optional[Sequence["tuple[str, bytes]"]] = None,
                  manifest: Optional[bytes] = None, label: str = INFO_LABEL) -> bytes:
    files, dirs = info_tree(readme, firmware, manifest)
    return make_fat(size, hidden_sectors=hidden_sectors, serial=serial, epoch=epoch, label=label,
                    files=files, dirs=dirs)


def firmware_json(*, device: str, release: str, manifest_version: int, written_by: str,
                  packs: Sequence[str], files: Sequence[dict]) -> bytes:
    """firmware.json, format 1 (info-fat.md 8): one line, keys sorted, no spaces, UTF-8.
    files: {"path", "bytes", "sha256", "source"} each; sorted by path, one entry a path."""
    seen = set()
    listed = []
    for f in sorted(files, key=lambda f: f["path"].encode("utf-8")):
        if f["path"] in seen:
            continue
        seen.add(f["path"])
        listed.append({"path": f["path"], "bytes": int(f["bytes"]), "sha256": f["sha256"],
                       "source": f["source"]})
    doc = {"format": FIRMWARE_JSON_FORMAT, "device": device, "release": release,
           "manifest_version": int(manifest_version), "written_by": written_by,
           "packs": [str(p) for p in packs], "files": listed}
    text = json.dumps(doc, sort_keys=True, separators=(",", ":"), ensure_ascii=False)
    return text.encode("utf-8")


def readme_text(template: str, *, model: str, release: str, device: str) -> bytes:
    text = (template.replace("@MODEL@", model).replace("@VERSION@", release)
            .replace("@DEVICE@", device))
    left = re.search(r"@[A-Z_]+@", text)
    if left:
        raise Refused("the README template has an unknown placeholder: %s" % left.group(0))
    text = text.replace("\r\n", "\n").replace("\n", "\r\n")
    return text.encode("utf-8")


def cmd_info(args: argparse.Namespace) -> int:
    with open(args.cfg, encoding="utf-8") as f:
        images, problems = gpt_check.genimage_layout(f.read())
    if problems or len(images) != 1:
        raise Refused("%s: not a one-image genimage.cfg" % args.cfg)
    parts = [p for p in images[0]["partitions"] if p["name"] == gpt_check.THIMSY_INFO[0]]
    if len(parts) != 1:
        raise Refused("%s has no %r partition" % (args.cfg, gpt_check.THIMSY_INFO[0]))
    p = parts[0]
    with open(args.readme, encoding="utf-8") as f:
        readme = readme_text(f.read(), model=args.model or args.device, release=args.release,
                             device=args.device)
    blob = make_info_fat(p["size"], hidden_sectors=p["offset"] // SECTOR,
                         serial=volume_serial(args.release, args.device), epoch=args.epoch,
                         readme=readme)   # no firmware: the installer writes it (info-fat.md)
    tmp = args.out + ".tmp"
    with open(tmp, "wb") as f:
        f.write(blob)
    os.replace(tmp, args.out)
    return 0


# --------------------------------------------------------------------------


def _device_id(text: str) -> str:
    if not re.match(r"^[a-z0-9][a-z0-9-]*$", text):
        raise argparse.ArgumentTypeError("bad device id %r" % text)
    return text


def _release(text: str) -> str:
    if not text or any(c.isspace() or c == ":" for c in text):
        raise argparse.ArgumentTypeError("bad release %r (no spaces or colons)" % text)
    return text


def cmd_blank(args: argparse.Namespace) -> int:
    with open(args.card, "r+b") as f:
        f.seek(0, os.SEEK_END)
        if f.tell() < max(gpt_check.RECORD_OFFSETS) + SECTOR:
            raise Refused("%s is too small for a card" % args.card)
        for at in gpt_check.RECORD_OFFSETS:
            f.seek(at)
            f.write(gpt_check.make_record())
    return 0


def start_conf(device: dict, layout: str) -> str:
    """What thimsy-start reads of the device (src/thimsy-update/src/start_main.cpp)."""
    if gpt_check.CARD_LAYOUTS[layout][0] != device.get("family"):
        raise Refused("the layout %s is not one of family %s" % (layout, device.get("family")))
    rotation = (device.get("panel") or {}).get("rotation", 0)
    if rotation not in (0, 90, 180, 270):
        raise Refused("%s: the panel's rotation %r" % (device.get("id"), rotation))
    return "device=%s\nlayout=%s\nrotation=%d\n" % (device["id"], layout, rotation)


def cmd_start(args: argparse.Namespace) -> int:
    with open(args.device_json, encoding="utf-8") as f:
        conf = start_conf(json.load(f), args.layout)
    pictures = sorted(n for n in os.listdir(args.pictures) if n.endswith(".pack"))
    if not pictures:
        raise Refused("no picture (*.pack) in %s" % args.pictures)
    shutil.rmtree(args.out, ignore_errors=True)
    for name in ("dev", "proc", "sys", "games", "pictures"):
        os.makedirs(os.path.join(args.out, name))
    for name in pictures:
        shutil.copyfile(os.path.join(args.pictures, name), os.path.join(args.out, "pictures", name))
    shutil.copyfile(args.init, os.path.join(args.out, "init"))
    os.chmod(os.path.join(args.out, "init"), 0o755)
    with open(os.path.join(args.out, "start.conf"), "w", encoding="utf-8", newline="\n") as f:
        f.write(conf)
    return 0


COMMANDS = {"cfg": cmd_cfg, "info": cmd_info, "blank": cmd_blank, "start": cmd_start}


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Per-device card parts (OA-2, OA-9).")
    sub = ap.add_subparsers(dest="cmd")
    c = sub.add_parser("cfg", help="the board's genimage.cfg with the pinned GPT GUIDs")
    c.add_argument("cfg")
    c.add_argument("--family", required=True, choices=sorted(gpt_check.FAMILIES),
                   help="the SoC family (gpt_check's idbloader rules)")
    c.add_argument("--bundle", metavar="CONF", help="program_pack.py's bundle.conf: the image gets its bundle")
    i = sub.add_parser("info", help="entry 5's FAT image")
    i.add_argument("--cfg", required=True)
    i.add_argument("--model", default="")
    i.add_argument("--epoch", type=int, default=0)
    i.add_argument("--readme", default=DEFAULT_README)
    for s in (c, i):
        s.add_argument("--release", required=True, type=_release)
        s.add_argument("--device", required=True, type=_device_id)
        s.add_argument("-o", "--out", required=True)
    b = sub.add_parser("blank", help="put the blank update record on a written card image")
    b.add_argument("card")
    t = sub.add_parser("start", help="the folder a device's start system is packed from")
    t.add_argument("--pictures", required=True)
    t.add_argument("--init", required=True)
    t.add_argument("--device-json", required=True)
    t.add_argument("--layout", required=True, choices=sorted(gpt_check.CARD_LAYOUTS))
    t.add_argument("-o", "--out", required=True)
    args = ap.parse_args(argv)
    if args.cmd is None:
        ap.print_usage(sys.stderr)
        return 2
    try:
        return COMMANDS[args.cmd](args)
    except Refused as exc:
        print("card_image: %s" % exc, file=sys.stderr)
        return 1
    except (OSError, ValueError) as exc:
        print("card_image: %s" % exc, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
