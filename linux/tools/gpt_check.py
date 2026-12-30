#!/usr/bin/env python3
"""Check a Thimsy card image's GPT, or a genimage.cfg, against the card layout.

An independent GPT reader (it shares no code with genimage or sfdisk), run by
post-image.d/40-gpt-check.sh on every image genimage writes, and by
linux/tests/test_layout.py on every board's genimage.cfg. Design: E.6 of
docs/linux/IMPLEMENTATION.md, decisions I7 and I39, plan 8.2 and risk 13.

What it checks in an image:
  - the protective MBR (signature, one 0xEE entry from LBA 1 over the disk);
  - the primary and backup GPT headers (signature, revision, size, CRC32,
    self and alternate LBAs, usable range) and that they agree;
  - the entry arrays' CRC32, and that the backup array equals the primary;
  - each entry: type GUID (mixed-endian on disk), UTF-16LE name, range inside
    the usable area, no overlaps, 1 MiB alignment;
  - the raw idbloader region (RK3566: sector 64) after the primary entry array
    and ending before the first partition, with the "RKNS" header the RK3566
    boot ROM needs;
  - the Thimsy layout (E.6): entries 1 to 5 named uboot, boot, root, data,
    info with their types, uboot and boot tiled from LBA 16384 with a spare as
    large as each, then root, data and info right behind one another (there is
    one system on a card, CU-ONE-COPY); on a card that has booted, games is
    entry 6; with --card-layout, root has that layout's size;
  - the update record (linux/docs/update.md): both copies there, whole and the
    same, and in a written image the blank one;
  - info's size (DEVICE-CATALOG.md 6.1, 6.5): with --info-mib (the board's
    card.conf CARD_INFO_MIB), exactly that; without it, a size the rule
    allows: a multiple of 32 MiB up to 256 MiB (OA-61, OA-63), or QEMU's
    1 MiB (no firmware pack);
  - the tail (E.6, device-safety-2): a written image ends IMAGE_TAIL_MIB after
    the 1 MiB boundary that ends its last entry, and games starts
    GAMES_GAP_MIB after that boundary, so the image's backup GPT ends at least
    1 MiB before games and writing the image again over a used card leaves
    the old library's boot region (its first 24 sectors) intact;
  - the vold rule: Android's vold makes a public volume of every entry typed
    Microsoft basic data or Linux filesystem data. A card has exactly one, at
    entry 7 or lower, and it carries a filesystem. In a written image it is
    info, entry 5, a FAT, so Android mounts something and never offers
    to set up (format) the card before its first boot (OA-2); on a card that
    has booted it is games, and info is retyped Linux reserved, so a card with
    info retyped and no games fails: Android would offer to format it;
  - no entry has a GPT attribute set (G2b-10): hidden, read-only or no drive
    letter would keep a PC from showing or writing info or games;
  - the GUIDs (OA-9): the disk GUID and every entry's unique GUID are set and
    unique. With --release and --device, a written image's GUIDs are the ones
    pinned for that release and device (pinned_guid(), name-based, so a
    rebuild is byte-identical); a card that has booted carries none of the
    image's name-based GUIDs any more (D60firstboot makes them random);
  - an updated card (linux/docs/update.md, thimsy-update): with --mode card,
    uboot and boot may each name either half of their pair, and while an update
    waits entry 8 (boot_next) names boot's other half. A written image always
    names the first halves and has no entry 8;
  - a new card's bundle (linux/docs/programs.md 2), with --bundle: the image ends
    IMAGE_TAIL_MIB after it, the guard is whole at the place where games will
    start, the bundle lies behind the room for the copies and outside every entry,
    and its header and content fit its id.

Exit codes: 0 every check passed; 1 a check failed; 2 usage error or the input
could not be read. --json prints the findings and the parsed table as JSON.

Python 3.8+, standard library only.
"""
from __future__ import annotations

import argparse
import binascii
import hashlib
import json
import os
import re
import struct
import sys
import uuid
from typing import Any, Dict, List, Optional, Set, Tuple

MIB = 1024 * 1024

# Type GUIDs, canonical (upper-case) form.
GUID_BASIC_DATA = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"
GUID_LINUX_FS = "0FC63DAF-8483-4772-8E79-3D69D8477DE4"
GUID_LINUX_RESERVED = "8DA63339-0007-60C0-C436-083AC8230908"
GUID_ROOT_ARM64 = "B921B045-1DF0-41C3-AF44-4C6F280D3FAE"
GUID_LINUX_HOME = "933AC7E1-2EB4-4F13-B844-0E14E2AEF915"
GUID_ANDROID_META = "19A710A2-B3CA-11E4-B026-10604B889DCF"
GUID_ANDROID_EXPAND = "193D1EA4-B3CA-11E4-B075-10604B889DCF"

# Types Android's vold makes a public volume of (Disk.cpp: basic data and
# Linux filesystem data, whatever the entry number; plan 8.2).
VOLD_PUBLIC_TYPES = {GUID_BASIC_DATA: "Microsoft basic data",
                     GUID_LINUX_FS: "Linux filesystem data"}
# Types that make vold offer adoptable (private) storage: never on a card.
VOLD_PRIVATE_TYPES = {GUID_ANDROID_META: "Android meta",
                      GUID_ANDROID_EXPAND: "Android expand"}
VOLD_MAX_ENTRY = 7  # vold's minor-number arithmetic: MMC has 8 minors a disk

# E.6: the written image's entries, in order. info (entry 5, OA-2) is a FAT
# with a README and the device's firmware pack (DEVICE-CATALOG.md 6.1): the
# one entry vold mounts before the first boot.
# games (entry 6) is created on the device at first boot and is never in a
# written image (I39); once it is ready, D60firstboot retypes info Linux
# reserved, so a card always has exactly one vold-mounted entry.
THIMSY_INFO = ("info", GUID_BASIC_DATA)
THIMSY_LAYOUT: List[Tuple[str, str]] = [
    ("uboot", GUID_LINUX_RESERVED),
    ("boot", GUID_LINUX_RESERVED),
    ("root", GUID_ROOT_ARM64),
    ("data", GUID_LINUX_HOME),
    THIMSY_INFO,
]
INFO_INDEX = 5
# info's size (DEVICE-CATALOG.md 6.1, 6.5): whole 32 MiB steps up to 256 MiB
# (OA-61; OA-63 adds the padding), or 1 MiB on a layout with no firmware pack
# (QEMU). A family's own size is its card.conf's CARD_INFO_MIB (--info-mib).
INFO_STEP_MIB = 32
INFO_MAX_MIB = 256
INFO_NO_PACK_MIB = 1
INFO_RETIRED_TYPE = GUID_LINUX_RESERVED
THIMSY_GAMES = ("games", GUID_BASIC_DATA)
GAMES_INDEX = 6
assert THIMSY_LAYOUT[INFO_INDEX - 1] == THIMSY_INFO and GAMES_INDEX == len(THIMSY_LAYOUT) + 1

# OA-9: a written image's GPT GUIDs, pinned per release and device. Name-based
# (version 5) under a fixed namespace, so a rebuild gives the same bytes; a
# random GUID (the kernel's, sfdisk's, the installer's) is version 4, so a
# card still carrying the image's GUIDs can be told by their version.
GPT_NAMESPACE = uuid.uuid5(uuid.NAMESPACE_URL, "thimsy:gpt")
PINNED_VERSION = 5
LAYOUT_BASE_LBA = 16384      # the SPL finds uboot by name; FlipBase pins 16384
# device-safety-2: the written image ends IMAGE_TAIL_MIB after its last entry
# (genimage.cfg's image size; the backup GPT is its last 33 sectors), and
# D60firstboot's games entry starts GAMES_GAP_MIB after it (its GAP_MIB).
IMAGE_TAIL_MIB = 1
GAMES_GAP_MIB = 2
assert (GAMES_GAP_MIB - IMAGE_TAIL_MIB) * MIB >= MIB
TILED_REGIONS = ("uboot", "boot")   # each followed by an equal spare
# The layouts of a card by name (its root's /usr/share/thimsy/card-layout, an update file's
# "layout"): the family and root's size in MiB. "1" is the release's; "test1g" holds a system
# that still has the programs in it, and no release is made with it (CU-ONE-COPY).
CARD_LAYOUTS: Dict[str, Tuple[str, int]] = {
    "rk3566-1": ("rk3566", 512),
    "rk3566-test1g": ("rk3566", 1024),
    "qemu-1": ("qemu-aarch64-virt", 512),
    "qemu-test1g": ("qemu-aarch64-virt", 1024),
}
# The update record: 512 bytes that end at 8 MiB and, a second time, at 6 MiB (src/thimsy-update's
# Record.h). The blank one says that no update is on its way; card_image.py writes it into an image.
RECORD_OFFSETS = (8 * MIB - 512, 6 * MIB - 512)
RECORD_MAGIC = b"THIMUPD2"
# An updated card (linux/docs/update.md, thimsy-update's Card.h): each region
# names the half it boots from, the other half is spare, and while an update waits
# entry 8 names the new boot half, with boot's type. Entry 7 is kept free for a
# later update of the loader. Neither is a type vold mounts.
THIMSY_NEXT: List[Tuple[int, str, str, str]] = [
    (8, "boot_next", "boot", GUID_LINUX_RESERVED),
]
NEXT_NAMES = {name: (index, region, guid) for index, name, region, guid in THIMSY_NEXT}


def make_record(body: bytes = b"") -> bytes:
    """A record's sector: the magic, the body, and the CRC-32 twice, in U-Boot's byte order and ours."""
    data = (RECORD_MAGIC + body).ljust(504, b"\0")
    return data + struct.pack(">I", crc32(data)) + struct.pack("<I", crc32(data))


def record_good(sector: bytes) -> bool:
    """As thimsy-update and the boot script see it: the magic, and one good CRC word in either order."""
    if len(sector) != 512 or sector[:8] != RECORD_MAGIC:
        return False
    want = crc32(sector[:504])
    return any(w in (struct.pack(">I", want), struct.pack("<I", want)) for w in (sector[504:508], sector[508:512]))


# A new card's bundle (linux/docs/programs.md 2): the programs and the free games, raw, behind the place where games
# will be, and in games' first 64 KiB the guard, the text that says where. program_pack.py makes both.
GUARD_SIZE = 64 << 10
GUARD_MAGIC = b"THIMSYCARD1\n"
GUARD_LINE = b"THIMSY NEW CARD\n"
BUNDLE_MAGIC = b"THIMSYBUNDLE1\n"
BUNDLE_KEYS = ("bundle.start", "bundle.size", "bundle.copy", "bundle.id")


def guard_bytes(conf: Dict[str, Any]) -> bytes:
    """Never zeros: a program that leaves out empty areas when it writes an image has to overwrite an old library too."""
    text = GUARD_MAGIC + "".join("%s=%s\n" % (k, conf[k]) for k in ("bundle.start", "bundle.size", "bundle.id")).encode()
    return text.ljust(512, b"\0") + GUARD_LINE * ((GUARD_SIZE - 512) // len(GUARD_LINE))


def bundle_header(ident: str) -> bytes:
    return (BUNDLE_MAGIC + b"id=%s\n" % ident.encode()).ljust(MIB, b"\0")


def read_bundle_conf(path: str) -> Dict[str, Any]:
    """bundle.conf: start in 512-byte sectors, size and copy in bytes, and the id. ValueError for anything else."""
    conf: Dict[str, Any] = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            key, eq, value = line.rstrip("\n").partition("=")
            if not eq or key not in BUNDLE_KEYS or key in conf:
                raise ValueError("%s: not a bundle's line: %r" % (path, line))
            conf[key] = value if key == "bundle.id" else int(value)
    if set(conf) != set(BUNDLE_KEYS) or not re.match(r"[0-9a-f]{64}\Z", conf["bundle.id"]):
        raise ValueError("%s does not have all of %s" % (path, ", ".join(BUNDLE_KEYS)))
    if conf["bundle.start"] * 512 % MIB or conf["bundle.size"] % MIB or conf["bundle.size"] <= MIB:
        raise ValueError("%s: a bundle starts on a whole MiB and is a header of 1 MiB and whole MiB behind it" % path)
    return conf


def info_mib_allowed(mib: int) -> bool:
    """An info size in MiB the layout rule allows (DEVICE-CATALOG.md 6.5)."""
    return mib == INFO_NO_PACK_MIB or (0 < mib <= INFO_MAX_MIB and mib % INFO_STEP_MIB == 0)


INFO_RULE = ("1 MiB (no firmware pack, QEMU) or a multiple of %d MiB up to %d MiB (OA-61)"
             % (INFO_STEP_MIB, INFO_MAX_MIB))

# Per family: where the raw first-stage loader sits (in 512-byte sectors).
FAMILIES: Dict[str, Dict[str, Any]] = {
    "rk3566": {"idbloader_lba": 64, "idbloader_magic": b"RKNS"},
    "qemu-aarch64-virt": {"idbloader_lba": None},
}

GPT_SIGNATURE = b"EFI PART"
GPT_REVISION = 0x00010000
GPT_HEADER_FMT = "<8sIIIIQQQQ16sQIII"
GPT_HEADER_LEN = struct.calcsize(GPT_HEADER_FMT)  # 92


class Report:
    def __init__(self) -> None:
        self.errors: List[str] = []
        self.warnings: List[str] = []
        self.info: Dict[str, Any] = {}

    def error(self, msg: str) -> None:
        self.errors.append(msg)

    def warn(self, msg: str) -> None:
        self.warnings.append(msg)

    @property
    def ok(self) -> bool:
        return not self.errors

    def as_dict(self) -> Dict[str, Any]:
        d: Dict[str, Any] = {"ok": self.ok, "errors": self.errors,
                             "warnings": self.warnings}
        d.update(self.info)
        return d


class Part:
    """One region of the card: a GPT entry, or a raw region (index None)."""

    def __init__(self, index: Optional[int], name: str, type_guid: str,
                 first_lba: int, last_lba: int, attrs: int = 0,
                 part_guid: str = "") -> None:
        self.index = index
        self.name = name
        self.type_guid = type_guid.upper()
        self.first_lba = first_lba
        self.last_lba = last_lba
        self.attrs = attrs
        self.part_guid = part_guid.upper()
        self.filesystem: Optional[str] = None

    @property
    def sectors(self) -> int:
        return self.last_lba - self.first_lba + 1

    def label(self) -> str:
        if self.index is None:
            return "raw region %r" % self.name
        return "entry %d (%r)" % (self.index, self.name)

    def as_dict(self, ss: int) -> Dict[str, Any]:
        d: Dict[str, Any] = {
            "index": self.index, "name": self.name, "type": self.type_guid,
            "type_name": type_name(self.type_guid),
            "first_lba": self.first_lba, "last_lba": self.last_lba,
            "offset": self.first_lba * ss, "size": self.sectors * ss,
        }
        if self.index is not None:
            d["guid"] = self.part_guid
            d["attributes"] = "0x%016x" % self.attrs
            d["filesystem"] = self.filesystem
        return d


def type_name(guid: str) -> str:
    names = {GUID_BASIC_DATA: "Microsoft basic data", GUID_LINUX_FS: "Linux filesystem data",
             GUID_LINUX_RESERVED: "Linux reserved", GUID_ROOT_ARM64: "Linux root (arm64)",
             GUID_LINUX_HOME: "Linux home", GUID_ANDROID_META: "Android meta",
             GUID_ANDROID_EXPAND: "Android expand"}
    return names.get(guid.upper(), "unknown")


def guid_from_disk(raw: bytes) -> str:
    """GPT stores GUIDs mixed-endian: the first three fields little-endian."""
    return str(uuid.UUID(bytes_le=bytes(raw))).upper()


def guid_to_disk(text: str) -> bytes:
    return uuid.UUID(text).bytes_le


def crc32(data: bytes) -> int:
    return binascii.crc32(data) & 0xFFFFFFFF


def pinned_guid(release: str, device: str, what: str) -> str:
    """The GUID a written image carries (OA-9): what is "disk" for the disk
    GUID, else "part:<name>" for the entry of that name. Upper case."""
    if not release or not device or not what:
        raise ValueError("a pinned GUID needs a release, a device and a name")
    return str(uuid.uuid5(GPT_NAMESPACE, "%s:%s:%s" % (release, device, what))).upper()


def pinned_guids(release: str, device: str, names: List[str]) -> Dict[str, str]:
    """{"disk": GUID, name: GUID, ...} for a device's image of a release."""
    out = {"disk": pinned_guid(release, device, "disk")}
    for n in names:
        out[n] = pinned_guid(release, device, "part:" + n)
    return out


def guid_version(text: str) -> Optional[int]:
    try:
        return uuid.UUID(text).version
    except ValueError:
        return None


# --------------------------------------------------------------------------
# Rules shared by images and genimage.cfg files


def check_layout(parts: List[Part], ss: int, rep: Report, *, mode: str,
                 family: Optional[str], thimsy: bool,
                 last_usable: Optional[int] = None,
                 entries_end_lba: Optional[int] = None,
                 idbloader: Optional[Part] = None, sniffed: bool = True,
                 info_mib: Optional[int] = None, card_layout: Optional[str] = None) -> None:
    """parts: the GPT entries in table order. idbloader: the raw region.
    sniffed: each vold-mounted entry's filesystem was read (an image), not
    unknown (a genimage.cfg). info_mib: the layout's info size in MiB (the
    board's CARD_INFO_MIB), else any size the rule allows."""
    # An updated card's entry 8 lies in boot's spare half, out of disk order;
    # check_next() checks it. Elsewhere they are ordinary
    # entries, so a written image that has them fails on its entry count.
    nexts: List[Part] = []
    if mode == "card" and thimsy:
        nexts = [p for p in parts if p.name in NEXT_NAMES]
        parts = [p for p in parts if p.name not in NEXT_NAMES]

    # Names: unique, non-empty.
    seen: Dict[str, int] = {}
    for p in parts + nexts:
        if not p.name:
            rep.error("%s has no name" % p.label())
        elif p.name in seen:
            rep.error("%s repeats the name of entry %d" % (p.label(), seen[p.name]))
        else:
            seen[p.name] = p.index or 0

    # Order and overlaps: table order is disk order (E.6), nothing overlaps.
    prev: Optional[Part] = None
    for p in parts:
        if p.last_lba < p.first_lba:
            rep.error("%s ends before it starts" % p.label())
        if prev is not None and p.first_lba <= prev.last_lba:
            rep.error("%s starts at LBA %d, inside or before %s (ends %d)"
                      % (p.label(), p.first_lba, prev.label(), prev.last_lba))
        prev = p

    # 1 MiB alignment of every start and size; an entry that runs to the end
    # of the usable area (games, grown at first boot) may end unaligned.
    align = MIB // ss if MIB % ss == 0 else None
    if align:
        for p in parts + nexts:
            if p.first_lba % align:
                rep.error("%s starts at LBA %d, not on a 1 MiB boundary"
                          % (p.label(), p.first_lba))
            if p.sectors % align and p.last_lba != last_usable:
                rep.error("%s is %d bytes, not a whole number of MiB"
                          % (p.label(), p.sectors * ss))

    if thimsy:
        for p in parts + nexts:
            if p.attrs:
                rep.error("%s has GPT attributes 0x%016x; Thimsy's entries have none (hidden, "
                          "read-only or no drive letter would keep a PC from using it)"
                          % (p.label(), p.attrs))

    # The raw idbloader: after the primary entry array, before every entry.
    fam = FAMILIES.get(family or "", {})
    want_idb = fam.get("idbloader_lba")
    if want_idb is not None:
        idb_lba = want_idb * 512 // ss
        if idbloader is None:
            rep.error("family %s needs the raw idbloader at sector %d; none found"
                      % (family, want_idb))
        else:
            if idbloader.first_lba != idb_lba:
                rep.error("the idbloader starts at LBA %d, not %d"
                          % (idbloader.first_lba, idb_lba))
            if entries_end_lba is not None and idbloader.first_lba <= entries_end_lba:
                rep.error("the idbloader (LBA %d) overlaps the primary GPT entry array "
                          "(ends LBA %d)" % (idbloader.first_lba, entries_end_lba))
            if parts:
                first = min(parts, key=lambda q: q.first_lba)
                if idbloader.last_lba >= first.first_lba:
                    rep.error("the idbloader region (LBA %d-%d) runs into %s at LBA %d"
                              % (idbloader.first_lba, idbloader.last_lba,
                                 first.label(), first.first_lba))
    elif idbloader is not None and family:
        rep.warn("family %s has no idbloader, but a raw region %r is present"
                 % (family, idbloader.name))

    if thimsy:
        check_thimsy_layout(parts, ss, rep, mode=mode, info_mib=info_mib, card_layout=card_layout)
        if nexts:
            check_next(parts, nexts, ss, rep)
    check_vold(parts + nexts, rep, mode=mode, thimsy=thimsy, sniffed=sniffed)


def check_records(copies: List[bytes], rep: Report, *, mode: str) -> None:
    good = [record_good(c) for c in copies]
    if mode == "image":
        for at, c in zip(RECORD_OFFSETS, copies):
            if c != make_record():
                rep.error("the update record at byte %d is not the blank one: tools/card_image.py "
                          "blank writes it after genimage (linux/docs/update.md)" % at)
    elif not any(good):
        rep.warn("neither copy of the update record is good: the next start of the system "
                 "writes them (linux/docs/update.md)")
    elif not all(good) or copies[0] != copies[1]:
        rep.warn("the update record's two copies differ: the next start writes them again")


def align_up(lba: int, ss: int) -> int:
    a = MIB // ss
    return (lba + a - 1) // a * a


def check_tail(parts: List[Part], ss: int, rep: Report, *, mode: str,
               image_sectors: Optional[int], bundle: Optional[Dict[str, Any]] = None) -> None:
    """device-safety-2: the image's end, and in a card the games entry's start. With a bundle
    the image ends behind that, and the bundle leaves the copies their room."""
    written = [p for p in parts if p.name in dict(THIMSY_LAYOUT)]
    if not written:
        return
    end = align_up(max(p.last_lba for p in written) + 1, ss)
    tail = IMAGE_TAIL_MIB * MIB // ss
    games_start = end + GAMES_GAP_MIB * MIB // ss
    if bundle is not None:
        start = bundle["bundle.start"] * 512 // ss
        stop = start + bundle["bundle.size"] // ss
        room = games_start + (GUARD_SIZE + bundle["bundle.copy"] + ss - 1) // ss
        if start < room:
            rep.error("the bundle starts at LBA %d; the copies of what is in it may reach LBA %d of "
                      "the games drive made there (LBA %d)" % (start, room, games_start))
        for p in parts:
            if p.first_lba < stop and start <= p.last_lba:
                rep.error("%s (LBA %d-%d) overlaps the bundle (LBA %d-%d)"
                          % (p.label(), p.first_lba, p.last_lba, start, stop - 1))
        if image_sectors is not None and image_sectors != stop + tail:
            rep.error("the image is %d sectors; it must end %d MiB after its bundle, at %d sectors"
                      % (image_sectors, IMAGE_TAIL_MIB, stop + tail))
        return
    if mode == "image" and image_sectors is not None and image_sectors != end + tail:
        rep.error("the image is %d sectors; it must end %d MiB after its last entry, at "
                  "%d sectors, so its backup GPT ends 1 MiB before games (LBA %d) and a "
                  "re-written image leaves the old library's boot region intact "
                  "(device-safety-2)" % (image_sectors, IMAGE_TAIL_MIB, end + tail, games_start))
    if mode == "card":
        for p in parts:
            if p.name == THIMSY_GAMES[0] and p.first_lba < games_start:
                rep.error("%s starts at LBA %d; games starts at LBA %d or later, %d MiB after "
                          "the last image entry, so a re-written image's backup GPT misses "
                          "its boot region (device-safety-2)"
                          % (p.label(), p.first_lba, games_start, GAMES_GAP_MIB))


def games_start_bytes(parts: List[Part], ss: int) -> int:
    """Where D60firstboot makes games: GAMES_GAP_MIB behind the last entry of a written image."""
    return align_up(max(p.last_lba for p in parts) + 1, ss) * ss + GAMES_GAP_MIB * MIB


def check_bundle(img: "Image", parts: List[Part], rep: Report, bundle: Dict[str, Any]) -> None:
    """The guard, the header, and the content by its id, where the conf says."""
    if not parts:
        return
    at = games_start_bytes(parts, img.ss)
    if img.read_at(at, GUARD_SIZE) != guard_bytes(bundle):
        rep.error("the guard at byte %d is not the bundle's: a card with an old library there "
                  "would be taken for a used one (linux/docs/programs.md 2)" % at)
    start = bundle["bundle.start"] * 512
    if img.read_at(start, MIB) != bundle_header(bundle["bundle.id"]):
        rep.error("no header of the bundle %s... at byte %d" % (bundle["bundle.id"][:12], start))
        return
    digest = hashlib.sha256()
    for _ in range(bundle["bundle.size"] // MIB - 1):
        digest.update(img.f.read(MIB))
    if digest.hexdigest() != bundle["bundle.id"]:
        rep.error("the bundle's content does not fit its id: a new card would get no programs")


def check_thimsy_layout(parts: List[Part], ss: int, rep: Report, *, mode: str,
                        info_mib: Optional[int] = None, card_layout: Optional[str] = None) -> None:
    want = list(THIMSY_LAYOUT)
    if mode == "card" and len(parts) > len(want):
        want.append(THIMSY_GAMES)
    names = [p.name for p in parts]
    if len(parts) != len(want):
        rep.error("the table has %d entries %s; a %s has %d: %s"
                  % (len(parts), names, "written image" if mode == "image" else "card",
                     len(want), [n for n, _ in want]))
    for i, (p, (name, guid)) in enumerate(zip(parts, want), 1):
        if p.name != name:
            rep.error("entry %d is named %r, expected %r" % (p.index or 0, p.name, name))
        elif p.index is not None and p.index != i:
            rep.error("%s is in table slot %d; E.6 puts it at entry %d" % (p.label(), p.index, i))
        ok = [guid]
        if mode == "card" and name == THIMSY_INFO[0]:
            ok.append(INFO_RETIRED_TYPE)   # retired by D60firstboot once games is ready
        if p.type_guid not in ok:
            rep.error("%s is typed %s (%s), expected %s"
                      % (p.label(), p.type_guid, type_name(p.type_guid),
                         " or ".join("%s (%s)" % (g, type_name(g)) for g in ok)))
    # Tiling: uboot's pair at LBA 16384 and boot's behind it, each of two equal
    # halves, then the one root and data. A written image names each pair's first
    # half; an updated card may name either.
    by = {p.name: p for p in parts}
    pairs = region_pairs(by, ss)
    for name, (pair, size) in pairs.items():
        p = by[name]
        halves = [pair] if mode == "image" else [pair, pair + size]
        if p.first_lba in halves:
            if p.first_lba != pair and name == "uboot":
                rep.warn("uboot names the second half of its pair (LBA %d): the card boots "
                         "only if the SPL follows the uboot entry, and thimsy-update never "
                         "moves it" % p.first_lba)
            continue
        if name == "uboot":
            rep.error("uboot starts at LBA %d; the SPL needs LBA %d"
                      % (p.first_lba, pair))
        else:
            prev = TILED_REGIONS[TILED_REGIONS.index(name) - 1]
            rep.error("%s starts at LBA %d; behind %s and its equal spare it must start at "
                      "LBA %d%s" % (name, p.first_lba, prev, pair,
                                    "" if mode == "image" else " (or %d, the pair's second "
                                    "half, on an updated card)" % (pair + size)))
    if "boot" in pairs and "root" in by:
        pair, size = pairs["boot"]
        want_start = pair + 2 * size
        if by["root"].first_lba != want_start:
            rep.error("root starts at LBA %d; behind boot and its equal spare it must "
                      "start at LBA %d" % (by["root"].first_lba, want_start))
    if "root" in by and "data" in by and by["data"].first_lba != by["root"].last_lba + 1:
        rep.error("data starts at LBA %d; it must start right behind root, at LBA %d (one "
                  "system on a card, CU-ONE-COPY)" % (by["data"].first_lba, by["root"].last_lba + 1))
    if card_layout is not None and "root" in by:
        root_mib = CARD_LAYOUTS[card_layout][1]
        if by["root"].sectors * ss != root_mib * MIB:
            rep.error("root is %d bytes; the card layout %s has %d MiB"
                      % (by["root"].sectors * ss, card_layout, root_mib))
    # info (OA-2): right behind data, so the tail rules count from its end; its
    # size the layout's (--info-mib) or one the rule allows (DEVICE-CATALOG 6.5).
    info = by.get(THIMSY_INFO[0])
    if info is not None and "data" in by:
        want_start = by["data"].last_lba + 1
        if info.first_lba != want_start:
            rep.error("info starts at LBA %d; it must start right behind data, at LBA %d "
                      "(OA-2)" % (info.first_lba, want_start))
    if info is not None:
        size = info.sectors * ss
        if info_mib is not None and not info_mib_allowed(info_mib):
            rep.error("--info-mib %d is not an info size the layout allows: %s"
                      % (info_mib, INFO_RULE))
        elif info_mib is not None:
            if size != info_mib * MIB:
                rep.error("info is %d bytes; the layout's is %d MiB (card.conf's CARD_INFO_MIB, "
                          "DEVICE-CATALOG.md 6.1)" % (size, info_mib))
        elif size % MIB or not info_mib_allowed(size // MIB):
            rep.error("info is %d bytes; it must be %s" % (size, INFO_RULE))


def region_pairs(by: Dict[str, Part], ss: int) -> Dict[str, Tuple[int, int]]:
    """Each tiled region's pair: (its first half's LBA, one half's sectors).
    The pairs follow one another from LBA 16384, each as long as two of its
    region; it stops at the first region the table lacks."""
    out: Dict[str, Tuple[int, int]] = {}
    pair = LAYOUT_BASE_LBA * 512 // ss
    for name in TILED_REGIONS:
        p = by.get(name)
        if p is None or p.sectors <= 0:
            break
        out[name] = (pair, p.sectors)
        pair += 2 * p.sectors
    return out


def check_next(parts: List[Part], nexts: List[Part], ss: int, rep: Report) -> None:
    """An update on its way (linux/docs/update.md): entry 8 names the spare half the
    new boot.img was written to. It sits in its own slot with boot's type and exactly
    covers the half boot does not name."""
    by = {p.name: p for p in parts}
    pairs = region_pairs(by, ss)
    for p in nexts:
        index, region, guid = NEXT_NAMES[p.name]
        if p.index is not None and p.index != index:
            rep.error("%s is in table slot %d; thimsy-update puts it at entry %d"
                      % (p.label(), p.index, index))
        if p.type_guid != guid:
            rep.error("%s is typed %s (%s); it takes %s's type, %s (%s)"
                      % (p.label(), p.type_guid, type_name(p.type_guid), region, guid,
                         type_name(guid)))
        if region not in pairs:
            rep.error("%s has no %s entry to pair with" % (p.label(), region))
            continue
        pair, size = pairs[region]
        active = by[region].first_lba
        spare = pair + size if active == pair else pair
        if p.first_lba != spare or p.sectors != size:
            rep.error("%s is LBA %d-%d; it must be %s's spare half, LBA %d-%d"
                      % (p.label(), p.first_lba, p.last_lba, region, spare, spare + size - 1))
    # It overlaps nothing.
    for i, a in enumerate(nexts):
        for b in parts + nexts[i + 1:]:
            if a.first_lba <= b.last_lba and b.first_lba <= a.last_lba:
                rep.error("%s (LBA %d-%d) overlaps %s (LBA %d-%d)"
                          % (a.label(), a.first_lba, a.last_lba, b.label(), b.first_lba,
                             b.last_lba))


def check_vold(parts: List[Part], rep: Report, *, mode: str, thimsy: bool = True,
               sniffed: bool = True) -> None:
    public = [p for p in parts if p.type_guid in VOLD_PUBLIC_TYPES]
    for p in parts:
        if p.type_guid in VOLD_PRIVATE_TYPES:
            rep.error("%s is typed %s: vold offers to adopt it as internal storage"
                      % (p.label(), VOLD_PRIVATE_TYPES[p.type_guid]))
    if mode == "image":
        info = None
        for p in public:
            if thimsy and p.name == THIMSY_INFO[0] and p.index == INFO_INDEX:
                info = p
                continue
            rep.error("%s is typed %s, which vold mounts; a written image has one such "
                      "entry, entry %d %r (OA-2; games is made at first boot, decision I39)"
                      % (p.label(), VOLD_PUBLIC_TYPES[p.type_guid], INFO_INDEX,
                         THIMSY_INFO[0]))
        if thimsy and info is None:
            rep.error("the written image has no entry %d %r typed Microsoft basic data: with "
                      "no volume vold can mount, Android offers to set up (format) the card "
                      "before its first boot (OA-2, device-safety-3)"
                      % (INFO_INDEX, THIMSY_INFO[0]))
        if info is not None and sniffed and info.filesystem not in (None, "vfat"):
            rep.error("%s carries %s; it must be FAT (OA-2)" % (info.label(), info.filesystem))
    elif len(public) > 1:
        rep.error("%d entries have a type vold mounts (%s); a card has exactly one"
                  % (len(public), ", ".join(p.label() for p in public)))
    elif not public:
        rep.error("no entry has a type vold mounts; a card has exactly one, games (or info "
                  "until games is ready): with none, Android offers to set up (format) the "
                  "card (OA-2)")
    for p in public:
        if p.index is not None and p.index > VOLD_MAX_ENTRY:
            rep.error("%s: vold only sees entries 1 to %d" % (p.label(), VOLD_MAX_ENTRY))
        if sniffed and p.filesystem is None:
            rep.error("%s is typed %s but carries no filesystem: vold reports it "
                      "unmountable and its format wizard repartitions the card (risk 13)"
                      % (p.label(), VOLD_PUBLIC_TYPES[p.type_guid]))


def check_guids(parts: List[Part], disk_guid: str, rep: Report, *, mode: str,
                thimsy: bool, release: Optional[str] = None,
                device: Optional[str] = None) -> None:
    """OA-9: set and unique; pinned in a written image, random on a booted card."""
    zero = "00000000-0000-0000-0000-000000000000"
    seen: Dict[str, str] = {}
    for label, g in [("the disk GUID", disk_guid)] + [
            ("%s's unique GUID" % p.label(), p.part_guid) for p in parts if p.index]:
        if not g or g == zero:
            rep.error("%s is zero" % label)
        elif g in seen:
            rep.error("%s %s repeats %s" % (label, g, seen[g]))
        else:
            seen[g] = label
    image_names = [n for n, _ in THIMSY_LAYOUT]
    if mode == "image" and release and device:
        want = pinned_guids(release, device, [p.name for p in parts if p.index])
        if disk_guid != want["disk"]:
            rep.error("the disk GUID is %s; the image of %r for %r pins %s (OA-9)"
                      % (disk_guid, release, device, want["disk"]))
        for p in parts:
            if p.index and p.part_guid != want[p.name]:
                rep.error("%s's unique GUID is %s; the image of %r for %r pins %s (OA-9)"
                          % (p.label(), p.part_guid, release, device, want[p.name]))
    if mode == "card" and thimsy:
        pinned = [label for label, g in [("the disk GUID", disk_guid)] + [
            ("%s's unique GUID" % p.label(), p.part_guid) for p in parts
            if p.index and p.name in image_names] if guid_version(g) == PINNED_VERSION]
        for label in pinned:
            rep.error("%s is still name-based, the image's pinned value: every card written "
                      "from the image shares it until D60firstboot (or the installer) makes "
                      "it random (OA-9)" % label)


# --------------------------------------------------------------------------
# Images


def sniff_filesystem(head: bytes) -> Optional[str]:
    """Name the filesystem whose signature the partition's first 4 KiB carry."""
    if head[3:11] == b"EXFAT   ":
        return "exfat"
    if head[3:11] == b"NTFS    ":
        return "ntfs"
    if head[510:512] == bytes((0x55, 0xAA)) and (head[82:87] == b"FAT32"
                                                 or head[54:59] in (b"FAT12", b"FAT16")):
        return "vfat"
    # ext2/3/4: superblock at byte 1024, magic 0xEF53 (LE) at +56.
    if head[1024 + 56:1024 + 58] == struct.pack("<H", 0xEF53):
        return "ext4"
    # EROFS: superblock at byte 1024, magic 0xE0F5E1E2 (LE).
    if head[1024:1028] == struct.pack("<I", 0xE0F5E1E2):
        return "erofs"
    return None


class Image:
    def __init__(self, path: str, ss: int) -> None:
        self.path = path
        self.ss = ss
        self.f = open(path, "rb")
        self.f.seek(0, os.SEEK_END)
        self.size = self.f.tell()

    def close(self) -> None:
        self.f.close()

    def read(self, lba: int, count: int = 1) -> bytes:
        if lba * self.ss >= self.size:   # a damaged header may name any LBA
            return b""
        self.f.seek(lba * self.ss)
        return self.f.read(count * self.ss)

    def read_at(self, offset: int, length: int) -> bytes:
        self.f.seek(offset)
        return self.f.read(length)


def parse_header(raw: bytes, ss: int, rep: Report, which: str,
                 expect_lba: int, last_lba: int) -> Optional[Dict[str, Any]]:
    if len(raw) < GPT_HEADER_LEN:
        rep.error("%s GPT header: short read" % which)
        return None
    (sig, rev, hsize, hcrc, reserved, my_lba, alt_lba, first_usable, last_usable,
     disk_guid, entries_lba, n_entries, entry_size, entries_crc) = struct.unpack_from(
        GPT_HEADER_FMT, raw)
    if sig != GPT_SIGNATURE:
        rep.error("%s GPT header at LBA %d: no 'EFI PART' signature" % (which, expect_lba))
        return None
    h = {"lba": my_lba, "alternate_lba": alt_lba, "first_usable_lba": first_usable,
         "last_usable_lba": last_usable, "disk_guid": guid_from_disk(disk_guid),
         "entries_lba": entries_lba, "entries": n_entries, "entry_size": entry_size,
         "entries_crc32": "0x%08x" % entries_crc, "header_size": hsize,
         "_entries_crc": entries_crc}
    if rev != GPT_REVISION:
        rep.error("%s GPT header: revision 0x%08x, expected 0x00010000" % (which, rev))
    if hsize < GPT_HEADER_LEN or hsize > ss:
        rep.error("%s GPT header: header size %d out of range" % (which, hsize))
        return None
    check = bytearray(raw[:hsize])
    check[16:20] = b"\0\0\0\0"
    if crc32(bytes(check)) != hcrc:
        rep.error("%s GPT header: CRC32 0x%08x does not match its contents (0x%08x)"
                  % (which, hcrc, crc32(bytes(check))))
    if reserved != 0:
        rep.error("%s GPT header: reserved field is not zero" % which)
    if any(raw[GPT_HEADER_LEN:hsize]):
        rep.error("%s GPT header: bytes after the defined fields are not zero" % which)
    if my_lba != expect_lba:
        rep.error("%s GPT header says it is at LBA %d, found at %d" % (which, my_lba, expect_lba))
    want_alt = last_lba if which == "primary" else 1
    if alt_lba != want_alt:
        rep.error("%s GPT header: alternate LBA %d, expected %d (the image has %d sectors)"
                  % (which, alt_lba, want_alt, last_lba + 1))
    if entry_size < 128 or entry_size % 128 or entry_size > 4096:
        rep.error("%s GPT header: entry size %d is not a multiple of 128" % (which, entry_size))
        return None
    if n_entries == 0 or n_entries > 4096:
        rep.error("%s GPT header: %d entries" % (which, n_entries))
        return None
    arr_sectors = (n_entries * entry_size + ss - 1) // ss
    h["_entries_sectors"] = arr_sectors
    if first_usable > last_usable or last_usable >= last_lba:
        rep.error("%s GPT header: usable range %d-%d is wrong for a disk of %d sectors"
                  % (which, first_usable, last_usable, last_lba + 1))
    if which == "primary":
        if entries_lba < 2 or entries_lba + arr_sectors > first_usable:
            rep.error("primary entry array (LBA %d, %d sectors) is not between the header "
                      "and the first usable LBA %d" % (entries_lba, arr_sectors, first_usable))
    else:
        if entries_lba <= last_usable or entries_lba + arr_sectors != last_lba:
            rep.error("backup entry array (LBA %d, %d sectors) is not between the last "
                      "usable LBA %d and the backup header" % (entries_lba, arr_sectors,
                                                             last_usable))
    return h


def parse_entries(raw: bytes, h: Dict[str, Any], rep: Report) -> List[Part]:
    parts: List[Part] = []
    size = h["entry_size"]
    for i in range(h["entries"]):
        e = raw[i * size:(i + 1) * size]
        if len(e) < 128:
            break
        tguid = e[0:16]
        if not any(tguid):
            if any(e):
                rep.error("entry %d has no type but is not empty" % (i + 1))
            continue
        first, last, attrs = struct.unpack_from("<QQQ", e, 32)
        name_raw = e[56:128]
        try:
            name = name_raw.decode("utf-16-le")
        except UnicodeDecodeError:
            rep.error("entry %d: name is not valid UTF-16LE" % (i + 1))
            name = name_raw.decode("utf-16-le", "replace")
        if "\0" in name:
            name, rest = name.split("\0", 1)
            if rest.strip("\0"):
                rep.error("entry %d: bytes after the name's terminator" % (i + 1))
        parts.append(Part(i + 1, name, guid_from_disk(tguid), first, last, attrs,
                          guid_from_disk(e[16:32])))
    return parts


def find_idbloader(img: Image, start_lba: int, limit_lba: int,
                   size_bytes: Optional[int]) -> Optional[Part]:
    """The raw loader's extent: its size if given, else its last non-zero sector.
    None if there is no loader: an empty file, or nothing but zeros."""
    if size_bytes is not None:
        if size_bytes <= 0:
            return None
        n = (size_bytes + img.ss - 1) // img.ss
        return Part(None, "idbloader", "", start_lba, start_lba + n - 1)
    end = None
    lba = start_lba
    chunk = 256
    while lba < limit_lba:
        n = min(chunk, limit_lba - lba)
        data = img.read(lba, n)
        if not data:
            break
        used = 0 if data == bytes(len(data)) else len(data.rstrip(b"\0"))
        if used:
            end = lba + (used - 1) // img.ss
        lba += n
    if end is None:
        return None
    return Part(None, "idbloader", "", start_lba, end)


def check_image(path: str, *, mode: str = "image", family: Optional[str] = None,
                thimsy: bool = True, ss: int = 512,
                idbloader_size: Optional[int] = None, release: Optional[str] = None,
                device: Optional[str] = None, info_mib: Optional[int] = None,
                card_layout: Optional[str] = None,
                bundle: Optional[Dict[str, Any]] = None) -> Report:
    rep = Report()
    img = Image(path, ss)
    try:
        _check_image(img, rep, mode=mode, family=family, thimsy=thimsy,
                     idbloader_size=idbloader_size, release=release, device=device,
                     info_mib=info_mib, card_layout=card_layout, bundle=bundle)
    finally:
        img.close()
    return rep


def _check_image(img: Image, rep: Report, *, mode: str, family: Optional[str],
                 thimsy: bool, idbloader_size: Optional[int], release: Optional[str],
                 device: Optional[str], info_mib: Optional[int] = None,
                 card_layout: Optional[str] = None,
                 bundle: Optional[Dict[str, Any]] = None) -> None:
    ss = img.ss
    if img.size % ss:
        rep.error("image size %d is not a multiple of the %d-byte sector" % (img.size, ss))
    n_sectors = img.size // ss
    rep.info["image"] = {"path": img.path, "bytes": img.size, "sector_size": ss,
                         "sectors": n_sectors}
    if n_sectors < 68:
        rep.error("image too small for a GPT (%d sectors)" % n_sectors)
        return
    last_lba = n_sectors - 1

    # Protective MBR.
    mbr = img.read(0)
    if mbr[510:512] != b"\x55\xaa":
        rep.error("protective MBR: no 0x55AA signature")
    want_len = min(n_sectors - 1, 0xFFFFFFFF)
    for i in range(4):
        e = mbr[446 + 16 * i:446 + 16 * (i + 1)]
        status, ptype = e[0], e[4]
        lba_start, lba_len = struct.unpack_from("<II", e, 8)
        if i == 0:
            if ptype != 0xEE:
                rep.error("protective MBR: entry 1 has type 0x%02x, expected 0xEE" % ptype)
            if status != 0:
                rep.error("protective MBR: entry 1 is marked bootable")
            if lba_start != 1:
                rep.error("protective MBR: entry 1 starts at LBA %d, expected 1" % lba_start)
            if lba_len != want_len:
                rep.error("protective MBR: entry 1 covers %d sectors, expected %d"
                          % (lba_len, want_len))
        elif any(e):
            rep.error("protective MBR: entry %d is not empty (a hybrid MBR)" % (i + 1))

    prim = parse_header(img.read(1), ss, rep, "primary", 1, last_lba)
    back = parse_header(img.read(last_lba), ss, rep, "backup", last_lba, last_lba)
    if prim is None:
        return
    p_raw = img.read(prim["entries_lba"], prim["_entries_sectors"])
    p_arr = p_raw[:prim["entries"] * prim["entry_size"]]
    if crc32(p_arr) != prim["_entries_crc"]:
        rep.error("primary entry array: CRC32 0x%08x, header says %s"
                  % (crc32(p_arr), prim["entries_crc32"]))
    if back is not None:
        for k in ("first_usable_lba", "last_usable_lba", "disk_guid", "entries",
                  "entry_size", "_entries_crc"):
            if prim[k] != back[k]:
                rep.error("backup GPT header's %s differs from the primary's"
                          % k.strip("_"))
        b_raw = img.read(back["entries_lba"], back["_entries_sectors"])
        b_arr = b_raw[:back["entries"] * back["entry_size"]]
        if crc32(b_arr) != back["_entries_crc"]:
            rep.error("backup entry array: CRC32 0x%08x, header says %s"
                      % (crc32(b_arr), back["entries_crc32"]))
        if b_arr != p_arr:
            rep.error("backup entry array differs from the primary")

    parts = parse_entries(p_arr, prim, rep)
    entries_end = prim["entries_lba"] + prim["_entries_sectors"] - 1
    for p in parts:
        if p.first_lba < prim["first_usable_lba"] or p.last_lba > prim["last_usable_lba"]:
            rep.error("%s (LBA %d-%d) is outside the usable range %d-%d"
                      % (p.label(), p.first_lba, p.last_lba, prim["first_usable_lba"],
                         prim["last_usable_lba"]))
        if p.type_guid in VOLD_PUBLIC_TYPES and p.first_lba < n_sectors:
            p.filesystem = sniff_filesystem(img.read_at(p.first_lba * ss, 4096))

    idb = None
    fam = FAMILIES.get(family or "", {})
    if fam.get("idbloader_lba") is not None:
        start = fam["idbloader_lba"] * 512 // ss
        # The update record bounds it too, so a damaged table never has the whole card read.
        record = min(RECORD_OFFSETS) // ss
        limit = min([p.first_lba for p in parts] + [n_sectors, record])
        idb = find_idbloader(img, start, limit, idbloader_size)
        if idb is not None and idb.last_lba >= record:
            rep.error("the idbloader region (LBA %d-%d) runs into the update record at LBA %d"
                      % (idb.first_lba, idb.last_lba, record))
        if idb is not None:
            head = img.read(start, 1)
            magic = head[:4]
            rep.info["idbloader"] = {"first_lba": idb.first_lba, "last_lba": idb.last_lba,
                                     "magic": magic.decode("latin-1")}
            if magic != fam["idbloader_magic"]:
                rep.error("the idbloader at LBA %d does not start with Rockchip's %r header: "
                          "the %s boot ROM takes nothing else, so the card never starts"
                          % (start, fam["idbloader_magic"].decode("ascii"), family))

    rep.info["gpt"] = {k: v for k, v in prim.items() if not k.startswith("_")}
    rep.info["entries"] = [p.as_dict(ss) for p in parts]
    check_layout(parts, ss, rep, mode=mode, family=family, thimsy=thimsy,
                 last_usable=prim["last_usable_lba"], entries_end_lba=entries_end,
                 idbloader=idb, info_mib=info_mib, card_layout=card_layout)
    check_guids(parts, prim["disk_guid"], rep, mode=mode, thimsy=thimsy, release=release,
                device=device)
    if thimsy:
        check_tail(parts, ss, rep, mode=mode, image_sectors=n_sectors, bundle=bundle)
        if bundle is not None:
            check_bundle(img, parts, rep, bundle)
        check_records([img.read_at(at, 512) for at in RECORD_OFFSETS], rep, mode=mode)


# --------------------------------------------------------------------------
# genimage.cfg (libconfuse syntax), read statically

_TOKEN = re.compile(r'''
    (?P<ws>\s+)
  | (?P<comment>\#[^\n]*|//[^\n]*|/\*.*?\*/)
  | (?P<string>"(?:[^"\\]|\\.)*")
  | (?P<punct>[{}=,;()])
  | (?P<word>[^\s{}=,;()"\#]+)
''', re.S | re.X)


def _tokens(text: str) -> List[Tuple[str, str]]:
    out: List[Tuple[str, str]] = []
    pos = 0
    while pos < len(text):
        m = _TOKEN.match(text, pos)
        if not m:
            raise ValueError("genimage.cfg: cannot parse at offset %d: %r"
                             % (pos, text[pos:pos + 20]))
        pos = m.end()
        kind = m.lastgroup or ""
        if kind in ("ws", "comment"):
            continue
        val = m.group(kind)
        if kind == "string":
            val = re.sub(r"\\(.)", r"\1", val[1:-1])
        out.append((kind, val))
    return out


def parse_genimage(text: str) -> List[Tuple[str, Optional[str], Any]]:
    """Parse into a list of (key, title, value); a section's value is a list."""
    toks = _tokens(text)
    pos = 0

    def block(end: Optional[str]) -> List[Tuple[str, Optional[str], Any]]:
        nonlocal pos
        items: List[Tuple[str, Optional[str], Any]] = []
        while pos < len(toks):
            kind, val = toks[pos]
            if kind == "punct" and val == end:
                pos += 1
                return items
            if kind == "punct" and val in ",;":
                pos += 1
                continue
            if kind not in ("word", "string"):
                raise ValueError("genimage.cfg: unexpected %r" % val)
            key = val
            pos += 1
            if pos >= len(toks):
                raise ValueError("genimage.cfg: %r at end of file" % key)
            kind2, val2 = toks[pos]
            if kind2 == "punct" and val2 == "=":
                pos += 1
                if pos >= len(toks) or toks[pos][0] not in ("word", "string"):
                    raise ValueError("genimage.cfg: %r has no value" % key)
                items.append((key, None, toks[pos][1]))
                pos += 1
                continue
            title = None
            if kind2 in ("word", "string"):
                title = val2
                pos += 1
            if pos >= len(toks) or toks[pos] != ("punct", "{"):
                raise ValueError("genimage.cfg: %r: expected '{' or '='" % key)
            pos += 1
            items.append((key, title, block("}")))
        if end is not None:
            raise ValueError("genimage.cfg: missing '}'")
        return items

    return block(None)


# genimage's own sizes (its strtoul_suffix) take no other letter but "s" (sectors).
_SIZE = re.compile(r"^(0x[0-9a-fA-F]+|\d+)([kKMG]?)$")


def parse_size(text: str) -> int:
    m = _SIZE.match(text.strip())
    if not m:
        raise ValueError("genimage.cfg: not a size: %r" % text)
    n = int(m.group(1), 0)
    return n * {"": 1, "k": 1024, "K": 1024, "M": MIB, "G": 1024 * MIB}[m.group(2)]


def _truth(val: str) -> bool:
    """libconfuse's booleans; genimage stops at any other word."""
    low = val.lower()
    if low in ("true", "yes", "on"):
        return True
    if low in ("false", "no", "off"):
        return False
    raise ValueError("genimage.cfg: not true or false: %r" % val)


# The options this reader knows the meaning of. genimage has more, and some change the
# card (bootable, read-only, hidden and no-automount set GPT attributes; gpt-no-backup
# leaves out the backup GPT), so any other is a problem until it is read here too.
IMAGE_OPTIONS = {"size", "hdimage", "partition"}
HDIMAGE_OPTIONS = {"partition-table-type", "gpt-location", "disk-uuid"}
PARTITION_OPTIONS = {"offset", "size", "image", "in-partition-table", "partition-type-uuid",
                     "partition-uuid"}


def genimage_layout(text: str) -> Tuple[List[Dict[str, Any]], List[str]]:
    """Every hdimage image in the file, with its partitions, in file order.

    Returns (images, problems). A partition without an explicit offset and
    size is a problem: the layout is fixed by E.6, not left to genimage. So
    are a second hdimage section, which genimage refuses, and any option
    outside the lists above.
    """
    problems: List[str] = []
    images: List[Dict[str, Any]] = []

    def known(where: str, body: List[Tuple[str, Optional[str], Any]], names: Set[str]) -> None:
        for k, _, _ in body:
            if k not in names:
                problems.append("%s: gpt_check does not know the option %r" % (where, k))

    for key, title, body in parse_genimage(text):
        if key != "image" or not isinstance(body, list):
            continue
        hd = [b for k, _, b in body if k == "hdimage"]
        if not hd:
            continue
        if len(hd) > 1:
            problems.append("%s: %d hdimage sections; genimage takes one" % (title, len(hd)))
        known("%s" % title, body, IMAGE_OPTIONS)
        known("%s: hdimage" % title, hd[0], HDIMAGE_OPTIONS)
        opts = {k: v for k, _, v in hd[0] if not isinstance(v, list)}
        image_opts = {k: v for k, _, v in body if not isinstance(v, list)}
        parts: List[Dict[str, Any]] = []
        for k, ptitle, pbody in body:
            if k != "partition":
                continue
            known("%s: partition %r" % (title, ptitle), pbody, PARTITION_OPTIONS)
            p = {kk: vv for kk, _, vv in pbody if not isinstance(vv, list)}
            entry: Dict[str, Any] = {"name": ptitle or "", "raw": p}
            for need in ("offset", "size"):
                if need not in p:
                    problems.append("%s: partition %r has no explicit %s" % (title, ptitle, need))
            entry["offset"] = parse_size(p["offset"]) if "offset" in p else None
            entry["size"] = parse_size(p["size"]) if "size" in p else None
            entry["in_table"] = _truth(p.get("in-partition-table", "true"))
            entry["type"] = p.get("partition-type-uuid", "").upper()
            entry["image"] = p.get("image")
            entry["uuid"] = p.get("partition-uuid", "").upper()
            parts.append(entry)
        images.append({"name": title, "hdimage": opts, "partitions": parts,
                       "gpt_location": (parse_size(opts["gpt-location"])
                                        if "gpt-location" in opts else None),
                       "size": parse_size(image_opts["size"]) if "size" in image_opts else None})
    return images, problems


def check_genimage(path: str, *, family: Optional[str] = None, thimsy: bool = True,
                   release: Optional[str] = None, device: Optional[str] = None,
                   info_mib: Optional[int] = None, card_layout: Optional[str] = None,
                   bundle: Optional[Dict[str, Any]] = None) -> Report:
    """A board's genimage.cfg, or with release and device the cfg
    tools/card_image.py wrote for that device: a board's has no GUIDs (they
    are pinned per device, OA-9), a device's has exactly the pinned ones.
    info_mib: the board's CARD_INFO_MIB, info's size in MiB. bundle: the
    device's cfg has the guard and this bundle as raw regions."""
    rep = Report()
    ss = 512   # genimage writes no other sector size
    with open(path, "r", encoding="utf-8") as f:
        text = f.read()
    try:
        images, problems = genimage_layout(text)
    except ValueError as exc:
        rep.error(str(exc))
        return rep
    for msg in problems:
        rep.error(msg)
    if not images:
        rep.error("%s defines no hdimage" % path)
    rep.info["images"] = []
    for im in images:
        opts = im["hdimage"]
        if opts.get("partition-table-type", "").lower() != "gpt":
            rep.error("image %s: partition-table-type is not \"gpt\"" % im["name"])
        if im["gpt_location"] not in (None, 2 * ss):
            rep.error("image %s: gpt-location moved from LBA 2" % im["name"])
        parts: List[Part] = []
        raw: List[Part] = []
        idx = 0
        for e in im["partitions"]:
            if e["offset"] is None or e["size"] is None:
                continue
            if e["offset"] % ss or e["size"] % ss:
                rep.error("image %s: partition %r is not sector-aligned" % (im["name"], e["name"]))
            first = e["offset"] // ss
            last = first + max(1, e["size"] // ss) - 1
            if e["in_table"]:
                idx += 1
                if not e["type"]:
                    rep.error("image %s: partition %r has no partition-type-uuid"
                              % (im["name"], e["name"]))
                elif not re.match(r"^[0-9A-F]{8}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{12}$",
                                  e["type"]):
                    rep.error("image %s: partition %r: %r is not a GUID"
                              % (im["name"], e["name"], e["type"]))
                parts.append(Part(idx, e["name"], e["type"], first, last,
                                  part_guid=e["uuid"]))
                if thimsy and e["name"] == THIMSY_INFO[0] and not e["image"]:
                    rep.error("image %s: partition %r names no image: a basic-data entry "
                              "without a filesystem (OA-2, risk 13)" % (im["name"], e["name"]))
            else:
                raw.append(Part(None, e["name"], "", first, last))
        idb = None
        fam = FAMILIES.get(family or "", {})
        if fam.get("idbloader_lba") is not None:
            want = fam["idbloader_lba"] * 512 // ss
            at = [r for r in raw if r.first_lba == want]
            idb = at[0] if at else (raw[0] if raw else None)
        behind: Dict[str, Tuple[int, int]] = {}
        if bundle is not None and parts:
            behind["guard"] = (games_start_bytes(parts, ss), GUARD_SIZE)
            behind["bundle"] = (bundle["bundle.start"] * 512, bundle["bundle.size"])
        for r in raw:
            if r is not idb and behind.pop(r.name, None) != (r.first_lba * ss, r.sectors * ss):
                rep.error("image %s: unexpected raw region %r" % (im["name"], r.name))
        for name in sorted(behind):
            rep.error("image %s: no raw region %r at its place" % (im["name"], name))
        # The primary GPT of 128 entries ends at LBA 33 (genimage's layout).
        check_layout(parts, ss, rep, mode="image", family=family, thimsy=thimsy,
                     entries_end_lba=33, idbloader=idb, sniffed=False, info_mib=info_mib,
                     card_layout=card_layout)
        disk_guid = opts.get("disk-uuid", "").upper()
        if release and device:
            check_guids(parts, disk_guid, rep, mode="image", thimsy=thimsy,
                        release=release, device=device)
        else:
            if disk_guid:
                rep.error("image %s: disk-uuid is set by hand; 30-genimage.sh pins it per "
                          "device (OA-9)" % im["name"])
            for p in parts:
                if p.part_guid:
                    rep.error("image %s: partition %r: partition-uuid is set by hand; "
                              "30-genimage.sh pins it per device (OA-9)" % (im["name"], p.name))
        if thimsy:
            if im["size"] is None:
                rep.error("image %s has no explicit size: it must end %d MiB after its last "
                          "entry (device-safety-2)" % (im["name"], IMAGE_TAIL_MIB))
            elif im["size"] % ss:
                rep.error("image %s: size is not sector-aligned" % im["name"])
            else:
                check_tail(parts, ss, rep, mode="image", image_sectors=im["size"] // ss, bundle=bundle)
        rep.info["images"].append({
            "name": im["name"],
            "entries": [p.as_dict(ss) for p in parts],
            "raw": [r.as_dict(ss) for r in raw],
        })
    return rep


# --------------------------------------------------------------------------


def family_from_path(path: str) -> Optional[str]:
    parent = os.path.basename(os.path.dirname(os.path.abspath(path)))
    return parent if parent in FAMILIES else None


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(
        description="Check a Thimsy card image's GPT (or a genimage.cfg) against E.6.")
    ap.add_argument("path", help="the image, or with --genimage the genimage.cfg")
    ap.add_argument("--genimage", action="store_true",
                    help="read PATH as a genimage.cfg instead of an image")
    ap.add_argument("--mode", choices=("image", "card"), default="image",
                    help="image: a written image, info the only vold-mounted entry "
                         "(default); card: a card that has booted, games instead once "
                         "formatted, and after an update either half of each pair and "
                         "a waiting update's entry 8")
    ap.add_argument("--family", choices=sorted(FAMILIES) + ["none"],
                    help="the SoC family (idbloader rules); from a board's genimage.cfg path "
                         "if omitted. An image needs it; none leaves the idbloader unchecked")
    ap.add_argument("--layout", choices=("thimsy", "none"), default="thimsy",
                    help="check E.6's names, types and tiling (default) or only GPT rules")
    ap.add_argument("--release", metavar="VERSION",
                    help="with --device: the image's GUIDs must be the ones pinned for them")
    ap.add_argument("--device", metavar="ID", help="the device id (with --release)")
    ap.add_argument("--info-mib", type=int, metavar="MIB",
                    help="info's size in MiB, the board's card.conf CARD_INFO_MIB; otherwise "
                         "any size the layout rule allows (DEVICE-CATALOG.md 6.5)")
    ap.add_argument("--card-layout", choices=sorted(CARD_LAYOUTS),
                    help="the card layout's name, card.conf's CARD_LAYOUT: root has its size")
    ap.add_argument("--bundle", metavar="CONF",
                    help="the image has the bundle this file names (program_pack.py's bundle.conf)")
    ap.add_argument("--idbloader-size", type=int, metavar="BYTES",
                    help="the idbloader's size; otherwise its last non-zero sector ends it")
    ap.add_argument("--sector-size", type=int, default=512, choices=(512, 4096))
    ap.add_argument("--json", action="store_true", help="print the result as JSON")
    args = ap.parse_args(argv)
    if bool(args.release) != bool(args.device):
        ap.error("--release and --device go together")
    if args.genimage and (args.mode == "card" or args.idbloader_size is not None):
        ap.error("--mode card and --idbloader-size go with an image, not with --genimage")
    if args.bundle and (args.mode == "card" or args.layout != "thimsy"):
        ap.error("--bundle goes with a written image in Thimsy's layout: the first start uses the bundle up")
    if args.mode == "card" and args.release:
        ap.error("--release and --device go with a written image: a card's GUIDs are random")
    if args.genimage and args.sector_size != 512:
        ap.error("--sector-size goes with an image: genimage writes 512-byte sectors only")
    if args.info_mib is not None and not info_mib_allowed(args.info_mib):
        ap.error("--info-mib %d is not an info size the layout allows: %s"
                 % (args.info_mib, INFO_RULE))

    if args.card_layout and args.family not in (None, CARD_LAYOUTS[args.card_layout][0]):
        ap.error("--card-layout %s is not one of family %s" % (args.card_layout, args.family))
    family = args.family
    if family is None:
        family = family_from_path(args.path)
        if family is None and not args.genimage and args.layout == "thimsy":
            ap.error("--family is needed to check the idbloader: %s, or none to leave it "
                     "unchecked" % ", ".join(sorted(FAMILIES)))
    if family == "none":
        family = None
    try:
        bundle = read_bundle_conf(args.bundle) if args.bundle else None
        if args.genimage:
            rep = check_genimage(args.path, family=family, thimsy=args.layout == "thimsy",
                                 release=args.release, device=args.device,
                                 info_mib=args.info_mib, card_layout=args.card_layout, bundle=bundle)
        else:
            rep = check_image(args.path, mode=args.mode, family=family,
                              thimsy=args.layout == "thimsy", ss=args.sector_size,
                              idbloader_size=args.idbloader_size, release=args.release,
                              device=args.device, info_mib=args.info_mib,
                              card_layout=args.card_layout, bundle=bundle)
    except (OSError, ValueError) as exc:
        print("gpt_check: %s: %s" % (args.path, exc), file=sys.stderr)
        return 2
    rep.info["family"] = family
    if args.json:
        print(json.dumps(rep.as_dict(), indent=2, sort_keys=True))
    else:
        for w in rep.warnings:
            print("warning: %s" % w)
        for e in rep.errors:
            print("FAIL: %s" % e)
        print("%s: %s" % (args.path, "ok" if rep.ok else "%d problem(s)" % len(rep.errors)))
    return 0 if rep.ok else 1


if __name__ == "__main__":
    sys.exit(main())
