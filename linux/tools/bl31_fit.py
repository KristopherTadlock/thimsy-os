#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Put a unit's own BL31 into an RK3566 card's U-Boot FIT (decision 18).

Decision 18 (RK3566): Thimsy boots the unit's own vendor BL31, read from the
unit and never redistributed; rkbin's BL31 is the fallback. A release can
only carry rkbin's (the build's u-boot.itb, hw-rk3566.fragment), so the
vendor BL31 is put in when a card is made for one unit: the installer reads
the unit's BL31 from where the unit keeps it (the ARC-D's eMMC `uboot`
partition, the ARC-S's stock card; board/rk3566/common/README.md, "BL31")
and rewrites the card's `uboot` partition with this tool's `swap`. This file
is the reference the installer's port follows (as card_image.py is for the
firmware pack); it is never run on the device and never sends anything
anywhere.

Subcommands:
  show FIT                    list the FIT's images (name, os, load, entry,
                              size) and check every hash node
  extract SRC --out DIR       write SRC's BL31 segments as DIR/atf-N.bin and
                              DIR/bl31.json (load, entry, sha256 per segment)
  swap FIT --bl31 SRC --out OUT [--max-size BYTES]
                              write FIT with its BL31 images replaced by
                              SRC's; everything else (U-Boot, its DTB, any
                              OP-TEE) is kept byte for byte

SRC is one of: a BL31 ELF (rkbin's bin/rk35/rk3568_bl31_v*.elf); a FIT that
holds BL31 images (a `uboot` partition read from a unit, or a u-boot.itb);
or a directory written by `extract`. A FIT source's BL31 images must each
carry a hash node and every hash must verify, so a truncated or misread
unit FIT is refused instead of being laundered into fresh hashes by
`extract` or `swap`, and its default configuration must load each of them
(a spare, or another board's, is not what the unit runs); `extract` records
in bl31.json what its source was (`source_kind`) and whether those hashes
were verified (`source_hashes_verified`), and an extract directory that does
not record that (written by an older tool) is refused -- re-extract it. An
ELF has no hashes to verify, and its extract records that honestly. A Rockchip trust
image ("BL3X", the legacy miniloader's trust.img) is refused with a
message: whether a unit keeps its BL31 that way is a Phase 0 check
(TODO.md, DEEPSLEEP).

The FIT's BL31 images are those with os = "arm-trusted-firmware" (binman's
and Rockchip's make_fit_atf.py's atf-N). `swap` writes atf-1..atf-N from the
source's segments (the one holding the entry point first), points each
configuration's firmware at atf-1 when it named a BL31 image, puts the rest
in its loadables where the old ones were (the default configuration gets
them at the end of its loadables when it named no BL31 at all, or nothing
would load the new BL31; another configuration that names none is left
alone), and recomputes the new images'
hash nodes (crc32, md5, sha1, sha256, sha384, sha512). A FIT with signature
nodes is refused (it cannot be re-signed here), and so is a BL31 that could
not start where it would be loaded: an empty segment, segments that overlap
each other or an image the default configuration loads, an entry point
outside them (a FIT's hashes do not cover its addresses). External data
keeps its kind (data-offset or data-position), each image 512-byte aligned;
embedded data stays embedded. The result is read back and every hash checked.

Exit codes: 0 ok; 1 a check failed (bad hash, too large); 2 usage or input
error.

Python 3.8+, standard library only.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import struct
import sys
import zlib
from typing import Dict, List, Optional, Sequence, Tuple

FDT_MAGIC = 0xD00DFEED
FDT_BEGIN_NODE, FDT_END_NODE, FDT_PROP, FDT_NOP, FDT_END = 1, 2, 3, 4, 9
ATF_OS = "arm-trusted-firmware"
ALIGN = 512
UBOOT_PARTITION_BYTES = 8 * 1024 * 1024  # board/rk3566/genimage.cfg: uboot, 8 MiB
EXTRACT_JSON = "bl31.json"
EXTRACT_FORMAT = 1
DATA_PROPS = ("data", "data-size", "data-offset", "data-position")


class InputError(Exception):
    """Bad input: exit 2."""


class CheckError(Exception):
    """A check failed: exit 1."""


# --------------------------------------------------------------------------
# A flattened device tree that keeps property order (a FIT is an FDT)


class Node:
    def __init__(self, name: str) -> None:
        self.name = name
        self.props: List[Tuple[str, bytes]] = []
        self.children: List["Node"] = []

    def get(self, prop: str) -> Optional[bytes]:
        for k, v in self.props:
            if k == prop:
                return v
        return None

    def has(self, prop: str) -> bool:
        return self.get(prop) is not None

    def set(self, prop: str, value: bytes) -> None:
        for i, (k, _) in enumerate(self.props):
            if k == prop:
                self.props[i] = (k, value)
                return
        self.props.append((prop, value))

    def delete(self, prop: str) -> None:
        self.props = [(k, v) for k, v in self.props if k != prop]

    def child(self, name: str) -> Optional["Node"]:
        for c in self.children:
            if c.name == name:
                return c
        return None

    def str(self, prop: str) -> Optional[str]:
        v = self.get(prop)
        if v is None:
            return None
        return v.split(b"\0", 1)[0].decode("utf-8", "replace")

    def strlist(self, prop: str) -> Optional[List[str]]:
        v = self.get(prop)
        if v is None:
            return None
        parts = v.split(b"\0")
        if v.endswith(b"\0"):
            parts = parts[:-1]
        return [p.decode("utf-8", "replace") for p in parts]

    def num(self, prop: str) -> Optional[int]:
        v = self.get(prop)
        if v is None:
            return None
        if len(v) == 4:
            return struct.unpack(">I", v)[0]
        if len(v) == 8:
            return struct.unpack(">Q", v)[0]
        raise InputError("%s: %s is %d bytes, not one or two cells" % (self.name, prop, len(v)))


def enc_str(text: str) -> bytes:
    return text.encode("utf-8") + b"\0"


def enc_strlist(items: Sequence[str]) -> bytes:
    return b"".join(enc_str(s) for s in items)


def enc_addr(value: int) -> bytes:
    """One cell below 4 GiB (what mkimage writes for a 32-bit address), else two."""
    if value < 0 or value >= 1 << 64:
        raise InputError("address 0x%x out of range" % value)
    return struct.pack(">I", value) if value < 1 << 32 else struct.pack(">Q", value)


def align(value: int, to: int) -> int:
    return (value + to - 1) // to * to


def parse_fdt(blob: bytes) -> Tuple[Node, int, List[Tuple[int, int]]]:
    """The root node, the header's total size and the memory reservations."""
    if len(blob) < 40:
        raise InputError("too short for an FDT header")
    (magic, total, off_struct, off_strings, off_rsv, version, _last, _cpu,
     size_strings, size_struct) = struct.unpack_from(">10I", blob)
    if magic != FDT_MAGIC:
        raise InputError("no FDT magic")
    if version < 17 or total > len(blob) or off_struct + size_struct > total or \
            off_strings + size_strings > total or off_rsv + 16 > total:
        raise InputError("FDT header out of range (version %d)" % version)
    rsv: List[Tuple[int, int]] = []
    pos = off_rsv
    while True:
        addr, size = struct.unpack_from(">QQ", blob, pos)
        pos += 16
        if addr == 0 and size == 0:
            break
        rsv.append((addr, size))
        if pos + 16 > total:
            raise InputError("FDT memory reservations run past the header's size")
    strings = blob[off_strings:off_strings + size_strings]

    def name_at(off: int) -> str:
        z = strings.find(b"\0", off)
        if off >= len(strings) or z < 0:
            raise InputError("FDT: property name offset %d out of range" % off)
        return strings[off:z].decode("ascii", "replace")

    pos, end = off_struct, off_struct + size_struct
    stack: List[Node] = []
    root: Optional[Node] = None
    while pos < end:
        (tok,) = struct.unpack_from(">I", blob, pos)
        pos += 4
        if tok == FDT_BEGIN_NODE:
            z = blob.index(b"\0", pos)
            node = Node(blob[pos:z].decode("ascii", "replace"))
            pos = align(z + 1, 4)
            if stack:
                stack[-1].children.append(node)
            elif root is None:
                root = node
            else:
                raise InputError("FDT has two roots")
            stack.append(node)
        elif tok == FDT_END_NODE:
            if not stack:
                raise InputError("FDT: unbalanced END_NODE")
            stack.pop()
        elif tok == FDT_PROP:
            length, nameoff = struct.unpack_from(">II", blob, pos)
            pos += 8
            if not stack:
                raise InputError("FDT: property outside a node")
            stack[-1].props.append((name_at(nameoff), bytes(blob[pos:pos + length])))
            pos = align(pos + length, 4)
        elif tok == FDT_NOP:
            continue
        elif tok == FDT_END:
            break
        else:
            raise InputError("FDT: bad token 0x%x at %d" % (tok, pos - 4))
    if root is None or stack:
        raise InputError("FDT: structure block incomplete")
    return root, total, rsv


def build_fdt(root: Node, rsv: Sequence[Tuple[int, int]] = (), pad_to: int = 4) -> bytes:
    """An FDT (version 17) for ROOT; total size rounded up to PAD_TO with zeros."""
    strings = bytearray()
    offsets: Dict[str, int] = {}
    body = bytearray()

    def stroff(name: str) -> int:
        if name not in offsets:
            offsets[name] = len(strings)
            strings.extend(enc_str(name))
        return offsets[name]

    def pad4() -> None:
        while len(body) % 4:
            body.append(0)

    def emit(node: Node) -> None:
        body.extend(struct.pack(">I", FDT_BEGIN_NODE))
        body.extend(node.name.encode("ascii") + b"\0")
        pad4()
        for k, v in node.props:
            body.extend(struct.pack(">III", FDT_PROP, len(v), stroff(k)))
            body.extend(v)
            pad4()
        for c in node.children:
            emit(c)
        body.extend(struct.pack(">I", FDT_END_NODE))

    emit(root)
    body.extend(struct.pack(">I", FDT_END))
    rsvmap = b"".join(struct.pack(">QQ", a, s) for a, s in rsv) + bytes(16)
    off_rsv = 40
    off_struct = off_rsv + len(rsvmap)
    off_strings = off_struct + len(body)
    end = off_strings + len(strings)
    total = align(end, pad_to)
    header = struct.pack(">10I", FDT_MAGIC, total, off_struct, off_strings, off_rsv,
                         17, 16, 0, len(strings), len(body))
    return header + rsvmap + bytes(body) + bytes(strings) + bytes(total - end)


# --------------------------------------------------------------------------
# FIT images


class Segment:
    """One BL31 image: its load address, entry point and bytes."""

    def __init__(self, load: int, entry: int, data: bytes) -> None:
        self.load = load
        self.entry = entry
        self.data = data

    def __repr__(self) -> str:
        return "Segment(load=0x%x, entry=0x%x, %d bytes)" % (self.load, self.entry, len(self.data))


def image_data(blob: bytes, fdt_size: int, node: Node) -> bytes:
    """An image's bytes: embedded, at data-position, or at data-offset past the FDT."""
    data = node.get("data")
    if data is not None:
        return data
    size = node.num("data-size")
    if size is None:
        raise InputError("image %r has no data" % node.name)
    if node.has("data-position"):
        off = node.num("data-position") or 0
    elif node.has("data-offset"):
        off = align(fdt_size, 4) + (node.num("data-offset") or 0)
    else:
        raise InputError("image %r has data-size but no data-offset or data-position" % node.name)
    data = blob[off:off + size]
    if len(data) != size:
        raise InputError("image %r's data runs past the end of the file" % node.name)
    return bytes(data)


def is_bl31(node: Node) -> bool:
    return node.str("os") == ATF_OS


def loaded_images(cfg: Optional[Node]) -> List[str]:
    """The names of the images a configuration has the loader load."""
    if cfg is None:
        return []
    return (cfg.strlist("firmware") or []) + (cfg.strlist("loadables") or [])


def has_signature(node: Node) -> bool:
    """By U-Boot's own rule: any name that starts so (signature, signature-1, signature@1)."""
    return any(c.name.startswith("signature") or has_signature(c) for c in node.children)


def hash_value(algo: str, data: bytes) -> bytes:
    if algo == "crc32":
        return struct.pack(">I", zlib.crc32(data) & 0xFFFFFFFF)
    if algo in ("md5", "sha1", "sha256", "sha384", "sha512"):
        return hashlib.new(algo, data).digest()
    raise InputError("hash algorithm %r is not supported" % algo)


def fit_parts(blob: bytes) -> Tuple[Node, int, List[Tuple[int, int]], Node, Node]:
    root, size, rsv = parse_fdt(blob)
    images = root.child("images")
    configs = root.child("configurations")
    if images is None or configs is None:
        raise InputError("not a FIT: no /images or /configurations")
    return root, size, rsv, images, configs


def default_config(configs: Node) -> Optional[Node]:
    name = configs.str("default")
    if name:
        c = configs.child(name)
        if c is not None:
            return c
    return configs.children[0] if configs.children else None


def image_hash_problems(blob: bytes, fdt_size: int, img: Node) -> List[str]:
    """One image's hash nodes checked against its data; the problems found."""
    data = image_data(blob, fdt_size, img)
    bad: List[str] = []
    for h in img.children:
        if not h.name.startswith("hash"):
            continue
        algo = h.str("algo") or ""
        want = h.get("value")
        if want is None:
            bad.append("%s/%s has no value" % (img.name, h.name))
        else:
            try:
                got = hash_value(algo, data)
            except InputError:
                bad.append("%s/%s: hash algorithm %r is not supported" % (img.name, h.name, algo))
            else:
                if got != want:
                    bad.append("%s/%s (%s) does not match" % (img.name, h.name, algo))
    return bad


def check_hashes(blob: bytes) -> List[str]:
    """Every image's hash nodes checked; the problems found (empty when all match)."""
    _root, size, _rsv, images, _configs = fit_parts(blob)
    bad: List[str] = []
    for img in images.children:
        bad.extend(image_hash_problems(blob, size, img))
    return bad


def fit_segments(blob: bytes) -> List[Segment]:
    """The BL31 images of a FIT, the default configuration's firmware first.

    Each BL31 image must carry at least one hash node and every hash must
    verify: this is how a unit's BL31 is read back, and a bad read (wrong
    offset, truncated pull, failing eMMC) must not be laundered into a
    card or an extract directory whose fresh hashes bless corrupt
    secure-world firmware. The default configuration must load each of
    them: a spare, or another board's, is not what the unit runs. (The
    installer's Rust port checks the same.)"""
    return _bl31_segments(blob, True)


def fit_segments_raw(blob: bytes) -> List[Segment]:
    """The BL31 images of a FIT `swap` just built, read back without the
    hash rule: `swap` has already checked every hash node it wrote and
    compares the segments byte for byte. A release FIT whose BL31 images
    carry no hash node (the template's choice, which the new images follow)
    must still swap; only a FIT read as a source must vouch for its BL31."""
    return _bl31_segments(blob, False)


def _bl31_segments(blob: bytes, verify: bool) -> List[Segment]:
    _root, size, _rsv, images, configs = fit_parts(blob)
    nodes = [n for n in images.children if is_bl31(n)]
    if not nodes:
        raise InputError("the FIT holds no BL31 image (os = %r)" % ATF_OS)
    cfg = default_config(configs)
    first = cfg.str("firmware") if cfg is not None else None
    nodes.sort(key=lambda n: 0 if n.name == first else 1)
    spare = [n.name for n in nodes if n.name not in loaded_images(cfg)]
    if verify and spare:
        raise InputError("the default configuration does not load BL31 image %s; which images "
                         "are this unit's BL31 is not certain" % ", ".join(spare))
    out = []
    for n in nodes:
        if verify:
            if not any(h.name.startswith("hash") for h in n.children):
                raise InputError("BL31 image %r has no hash node; refusing to trust it" % n.name)
            bad = image_hash_problems(blob, size, n)
            if bad:
                raise InputError("the source FIT's BL31 does not verify: " + "; ".join(bad))
        compression = n.str("compression")
        if compression is not None and compression != "none":
            raise InputError("BL31 image %r is compressed (%s); not handled" % (n.name, compression))
        load = n.num("load")
        if load is None:
            raise InputError("BL31 image %r has no load address" % n.name)
        entry = n.num("entry")
        out.append(Segment(load, load if entry is None else entry, image_data(blob, size, n)))
    return out


# --------------------------------------------------------------------------
# BL31 sources


def elf_segments(blob: bytes) -> List[Segment]:
    """PT_LOAD segments of an AArch64 ELF64 (by physical address, as binman's
    atf-bl31 splits it); the segment holding the entry point first."""
    if len(blob) < 64 or blob[:4] != b"\x7fELF":
        raise InputError("not an ELF file")
    if blob[4] != 2 or blob[5] != 1:
        raise InputError("not a little-endian ELF64 file")
    (machine,) = struct.unpack_from("<H", blob, 18)
    if machine != 183:
        raise InputError("ELF machine %d is not AArch64 (183)" % machine)
    (entry, phoff) = struct.unpack_from("<QQ", blob, 24)
    (phentsize, phnum) = struct.unpack_from("<HH", blob, 54)
    if phentsize < 56 or phoff + phnum * phentsize > len(blob):
        raise InputError("ELF program headers out of range")
    segs: List[Segment] = []
    for i in range(phnum):
        (ptype, _flags, offset, _vaddr, paddr, filesz, _memsz, _align) = \
            struct.unpack_from("<IIQQQQQQ", blob, phoff + i * phentsize)
        if ptype != 1 or filesz == 0:  # PT_LOAD with bytes in the file
            continue
        if offset + filesz > len(blob):
            raise InputError("ELF segment %d runs past the end of the file" % i)
        segs.append(Segment(paddr, entry, bytes(blob[offset:offset + filesz])))
    if not segs:
        raise InputError("the ELF has no loadable segment")
    segs.sort(key=lambda s: 0 if s.load <= entry < s.load + len(s.data) else 1)
    return segs


def read_extract(path: str) -> Tuple[List[Segment], str]:
    """Segments and the source kind the extract recorded ("fit",
    "extract" or "elf"), so re-extracting preserves it: an ELF-sourced
    extract re-extracted must not gain verified hashes it never had."""
    meta_path = os.path.join(path, EXTRACT_JSON)
    try:
        with open(meta_path, encoding="utf-8") as f:
            meta = json.load(f)
    except (OSError, ValueError) as e:
        raise InputError("%s: %s" % (meta_path, e))
    if meta.get("format") != EXTRACT_FORMAT or not meta.get("segments"):
        raise InputError("%s: not a bl31_fit.py extract (format %d)" % (meta_path, EXTRACT_FORMAT))
    # The segment sha256s below only prove the files match this index;
    # they say nothing about the source the index was made from. That
    # is what source_kind/source_hashes_verified record: a FIT (or an
    # extract of one) whose BL31 hash nodes verified at extract time,
    # or an ELF, which has no hashes to verify. An extract that does
    # not record it was written before the extract step verified the
    # source FIT, so its segments may be a bad read with fresh hashes:
    # refused, re-extract from the source.
    kind = meta.get("source_kind")
    verified = meta.get("source_hashes_verified")
    if not ((kind in ("fit", "extract") and verified is True)
            or (kind == "elf" and verified is False)):
        raise InputError(
            "%s: this extract does not record a verified source "
            "(source_kind/source_hashes_verified); re-extract it from "
            "the unit's FIT or ELF with this tool" % meta_path)
    segs = []
    for s in meta["segments"]:
        name = str(s.get("file", ""))
        if not re.match(r"^atf-[0-9]+\.bin$", name):
            raise InputError("%s: bad segment file name %r" % (meta_path, name))
        with open(os.path.join(path, name), "rb") as f:
            data = f.read()
        if hashlib.sha256(data).hexdigest() != s.get("sha256"):
            raise InputError("%s does not match the sha256 in %s" % (name, EXTRACT_JSON))
        segs.append(Segment(int(s["load"], 16), int(s["entry"], 16), data))
    return segs, kind


def read_source(path: str) -> Tuple[List[Segment], str]:
    """BL31 segments from an ELF, a FIT or an extract directory, and
    which of those it was ("elf", "fit" or "extract") -- what an
    extract of this source records as its source_kind. A FIT's BL31
    hashes and an extract's recorded verification are checked on the
    way in (fit_segments, read_extract); an ELF has none to check."""
    if os.path.isdir(path):
        segs, kind = read_extract(path)
        return segs, kind
    try:
        with open(path, "rb") as f:
            blob = f.read()
    except OSError as e:
        raise InputError(str(e))
    if blob[:4] == b"\x7fELF":
        return elf_segments(blob), "elf"
    if len(blob) >= 4 and struct.unpack(">I", blob[:4])[0] == FDT_MAGIC:
        return fit_segments(blob), "fit"
    if blob[:4] == b"BL3X":
        raise InputError("%s is a Rockchip trust image (BL3X); reading one is not written yet: "
                         "Phase 0 says whether a unit keeps its BL31 that way (TODO.md, DEEPSLEEP)"
                         % path)
    raise InputError("%s is neither a BL31 ELF, a FIT nor an extract directory" % path)


def write_extract(segs: Sequence[Segment], out: str, source_sha256: str,
                  source_kind: str) -> Dict[str, object]:
    os.makedirs(out, exist_ok=True)
    entries = []
    for i, s in enumerate(segs, 1):
        name = "atf-%d.bin" % i
        with open(os.path.join(out, name), "wb") as f:
            f.write(s.data)
        entries.append({"name": "atf-%d" % i, "file": name, "load": "0x%08x" % s.load,
                        "entry": "0x%08x" % s.entry, "size": len(s.data),
                        "sha256": hashlib.sha256(s.data).hexdigest()})
    meta = {"format": EXTRACT_FORMAT,
            "comment": "A unit's own BL31 (decision 18): never commit or redistribute this directory.",
            "source_sha256": source_sha256, "source_kind": source_kind,
            # fit_segments verified a FIT source's BL31 hash nodes and
            # read_extract verified an extract source's record and
            # segment hashes before this was written; an ELF has no
            # hashes, recorded as not verified.
            "source_hashes_verified": source_kind in ("fit", "extract"),
            "segments": entries}
    with open(os.path.join(out, EXTRACT_JSON), "w", encoding="utf-8", newline="\n") as f:
        json.dump(meta, f, indent=2)
        f.write("\n")
    return meta


# --------------------------------------------------------------------------
# The swap


def _new_bl31_nodes(template: Node, segs: Sequence[Segment], external: bool) -> List[Node]:
    nodes = []
    for i, s in enumerate(segs, 1):
        n = Node("atf-%d" % i)
        for k, v in template.props:
            if k in DATA_PROPS or k in ("load", "entry"):
                continue
            n.props.append((k, v))
        if external:
            n.props.append(("data-size", struct.pack(">I", len(s.data))))
        else:
            n.props.append(("data", s.data))
        n.props.append(("load", enc_addr(s.load)))
        n.props.append(("entry", enc_addr(s.entry)))
        for h in template.children:
            if not h.name.startswith("hash"):
                continue
            algo = h.str("algo") or ""
            hn = Node(h.name)
            hn.props = [(k, v) for k, v in h.props if k != "value"]
            hn.props.append(("value", hash_value(algo, s.data)))
            n.children.append(hn)
        nodes.append(n)
    return nodes


def _fix_config(cfg: Node, old: Sequence[str], new: Sequence[str], is_default: bool) -> None:
    fw_was_bl31 = cfg.str("firmware") in old
    loadables = cfg.strlist("loadables")
    if not (is_default or fw_was_bl31 or any(x in old for x in loadables or [])):
        return  # a variant that loads no BL31 keeps loading none
    rest = list(new)
    if fw_was_bl31:
        cfg.set("firmware", enc_str(new[0]))
        rest = rest[1:]
    if loadables is None:
        if rest:
            cfg.set("loadables", enc_strlist(rest))
        return
    first = next((i for i, x in enumerate(loadables) if x in old), len(loadables))
    kept_before = [x for x in loadables[:first] if x not in old]
    kept_after = [x for x in loadables[first:] if x not in old]
    cfg.set("loadables", enc_strlist(kept_before + rest + kept_after))


def _check_placement(segs: Sequence[Segment], loaded: Sequence[Tuple[str, int, int]]) -> None:
    """Refuses a BL31 that could not start where it would be loaded. LOADED is
    (name, load address, size) of the other images the default configuration loads."""
    for s in segs:
        if not s.data:
            raise InputError("the BL31 segment at 0x%x is empty" % s.load)
    entry = segs[0].entry
    if not any(s.load <= entry < s.load + len(s.data) for s in segs):
        raise InputError("the BL31 entry point 0x%x is not in any segment" % entry)
    spans = sorted((s.load, s.load + len(s.data)) for s in segs)
    if any(b[0] < a[1] for a, b in zip(spans, spans[1:])):
        raise InputError("the BL31 segments overlap in memory")
    for name, load, size in loaded:
        if any(start < load + size and load < end for start, end in spans):
            raise InputError("the new BL31 would be loaded over the image %r" % name)


def swap(blob: bytes, segs: Sequence[Segment], max_size: Optional[int] = UBOOT_PARTITION_BYTES) -> bytes:
    """BLOB (a FIT) with its BL31 images replaced by SEGS."""
    if not segs:
        raise InputError("no BL31 segments to put in")
    root, size, rsv, images, configs = fit_parts(blob)
    if has_signature(images) or has_signature(configs):
        raise InputError("the FIT is signed; a signed FIT cannot be rewritten here")
    old = [n for n in images.children if is_bl31(n)]
    if not old:
        raise InputError("the FIT holds no BL31 image (os = %r) to replace" % ATF_OS)
    position_mode = any(n.has("data-position") for n in images.children)
    data: Dict[int, bytes] = {}  # id(node) -> bytes, for images kept
    for n in images.children:
        if not is_bl31(n):
            data[id(n)] = image_data(blob, size, n)
    template = old[0]
    new_nodes = _new_bl31_nodes(template, segs, external=not template.has("data"))
    for n, s in zip(new_nodes, segs):
        data[id(n)] = s.data
    old_names = [n.name for n in old]
    new_names = [n.name for n in new_nodes]
    clash = set(new_names) & {n.name for n in images.children if not is_bl31(n)}
    if clash:
        raise InputError("the FIT already has a non-BL31 image named %s" % ", ".join(sorted(clash)))
    # The new images go where the first old one was (nothing before it is a BL31 image).
    at = images.children.index(old[0])
    images.children = images.children[:at] + new_nodes + \
        [n for n in images.children[at:] if not is_bl31(n)]
    default = default_config(configs)
    for cfg in configs.children:
        _fix_config(cfg, old_names, new_names, cfg is default)
    others = [(n.name, n.num("load"), len(data[id(n)])) for n in images.children
              if not is_bl31(n) and n.name in loaded_images(default)]
    _check_placement(segs, [(name, load, size) for name, load, size in others if load is not None])

    external = [n for n in images.children if not n.has("data")]
    for n in external:  # placeholders of the final width, so the FDT's size is known
        n.delete("data-offset")
        n.delete("data-position")
        n.set("data-size", struct.pack(">I", len(data[id(n)])))
        n.set("data-position" if position_mode else "data-offset", struct.pack(">I", 0))
    fdt_len = len(build_fdt(root, rsv, ALIGN))
    payload = bytearray()
    for n in external:
        off = len(payload)
        payload.extend(data[id(n)])
        payload.extend(bytes(align(len(payload), ALIGN) - len(payload)))
        n.set("data-position" if position_mode else "data-offset",
              struct.pack(">I", fdt_len + off if position_mode else off))
    head = build_fdt(root, rsv, ALIGN)
    if len(head) != fdt_len:
        raise CheckError("internal: the FDT changed size while placing the data")
    out = head + bytes(payload)
    if max_size is not None and len(out) > max_size:
        raise CheckError("the new FIT is %d bytes; the uboot partition holds %d" % (len(out), max_size))
    bad = check_hashes(out)
    if bad:
        raise CheckError("read-back: " + "; ".join(bad))
    got = fit_segments_raw(out)
    if [(s.load, s.entry, s.data) for s in got] != [(s.load, s.entry, s.data) for s in segs]:
        raise CheckError("read-back: the BL31 images are not the ones put in")
    return out


# --------------------------------------------------------------------------
# Command line


def describe(blob: bytes) -> List[str]:
    root, size, _rsv, images, configs = fit_parts(blob)
    lines = []
    for n in images.children:
        d = image_data(blob, size, n)
        load, entry = n.num("load"), n.num("entry")
        lines.append("%-12s %-22s load %-12s entry %-12s %8d bytes" % (
            n.name, n.str("os") or n.str("type") or "-",
            "-" if load is None else "0x%08x" % load,
            "-" if entry is None else "0x%08x" % entry, len(d)))
    for c in configs.children:
        lines.append("config %s: firmware %s, loadables %s" % (
            c.name, c.str("firmware") or "-", ",".join(c.strlist("loadables") or []) or "-"))
    return lines


def cmd_show(args: argparse.Namespace) -> int:
    with open(args.fit, "rb") as f:
        blob = f.read()
    for line in describe(blob):
        print(line)
    bad = check_hashes(blob)
    for b in bad:
        print("hash: %s" % b, file=sys.stderr)
    return 1 if bad else 0


def cmd_extract(args: argparse.Namespace) -> int:
    segs, source_kind = read_source(args.src)
    src_sha = ""
    if os.path.isfile(args.src):
        with open(args.src, "rb") as f:
            src_sha = hashlib.sha256(f.read()).hexdigest()
    meta = write_extract(segs, args.out, src_sha, source_kind)
    for s in meta["segments"]:  # type: ignore[union-attr]
        print("%s load %s entry %s %d bytes" % (s["name"], s["load"], s["entry"], s["size"]))
    return 0


def cmd_swap(args: argparse.Namespace) -> int:
    with open(args.fit, "rb") as f:
        blob = f.read()
    segs, _source_kind = read_source(args.bl31)
    out = swap(blob, segs, None if args.max_size == 0 else args.max_size)
    tmp = args.out + ".tmp"
    with open(tmp, "wb") as f:
        f.write(out)
    os.replace(tmp, args.out)
    print("%s: %d BL31 image(s), %d bytes" % (args.out, len(segs), len(out)))
    return 0


def main(argv: Optional[List[str]] = None) -> int:
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = p.add_subparsers(dest="cmd")
    s = sub.add_parser("show", help="list a FIT's images and check its hashes")
    s.add_argument("fit")
    s.set_defaults(func=cmd_show)
    s = sub.add_parser("extract", help="write a BL31's segments to a directory")
    s.add_argument("src")
    s.add_argument("--out", required=True)
    s.set_defaults(func=cmd_extract)
    s = sub.add_parser("swap", help="replace a FIT's BL31 images")
    s.add_argument("fit")
    s.add_argument("--bl31", required=True)
    s.add_argument("--out", required=True)
    s.add_argument("--max-size", type=int, default=UBOOT_PARTITION_BYTES,
                   help="largest result in bytes (default: the 8 MiB uboot partition; 0: no limit)")
    s.set_defaults(func=cmd_swap)
    args = p.parse_args(argv)
    if not getattr(args, "func", None):
        p.print_usage(sys.stderr)
        return 2
    try:
        return args.func(args)
    except InputError as e:
        print("bl31_fit: %s" % e, file=sys.stderr)
        return 2
    except CheckError as e:
        print("bl31_fit: %s" % e, file=sys.stderr)
        return 1
    except OSError as e:
        print("bl31_fit: %s" % e, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
