#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""Write a Thimsy Linux update file (linux/docs/update.md, "The update file").

  mkupdate.py whole --device ID --family NAME --layout NAME --version V [--release TEXT] [--commit SHA]
              [--loader N] --boot boot.img --root rootfs.erofs [--max-boot BYTES] [--max-root BYTES]
              -o OUT.update.tar
  mkupdate.py step --from OLD-full.update.tar --to NEW-full.update.tar -o OUT.update.tar
  mkupdate.py read FILE        print the manifest of an update file and check all of it
  mkupdate.py name FILE        the name the file should have

A POSIX ustar archive: "manifest" (key=value lines), root.map, boot.img and root.blocks. A whole file
holds the whole system; a step the 4 KiB blocks of the new system that are nowhere in the old one, and
boot.img only when it changed. Deterministic: the members' times are SOURCE_DATE_EPOCH (else 0), owner
0, mode 0644, so a rebuild gives the same bytes. Each image is checked against its entry's size (--max-*,
from genimage.cfg) so a file that would not fit is never published. thimsy-update (src/UpdateFile.cpp)
reads the same format.

Python 3.8+, standard library only.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import os
import re
import struct
import sys
import tarfile
from typing import BinaryIO, Dict, List, Optional, Tuple

FORMAT = 2
BLOCK = 4096
OWN = 0x80000000
CHUNK = 1 << 20
MEMBERS = ("manifest", "root.map", "boot.img", "root.blocks")
ID_RE = re.compile(r"^[a-z0-9][a-z0-9._-]*$")
Run = Tuple[int, int, bool]      # first block, how many, the update's own


def sha256_stream(f: BinaryIO) -> Tuple[str, int]:
    h = hashlib.sha256()
    size = 0
    while True:
        b = f.read(CHUNK)
        if not b:
            return h.hexdigest(), size
        h.update(b)
        size += len(b)


def parse_manifest(text: str) -> Dict[str, str]:
    kv: Dict[str, str] = {}
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if "=" not in line:
            raise ValueError("a manifest line without key=value: %r" % line)
        k, v = line.split("=", 1)
        k = k.strip()
        if k in kv:
            raise ValueError("manifest key %s twice" % k)
        kv[k] = v.strip()
    return kv


def encode_map(runs: List[Run]) -> bytes:
    return b"".join(struct.pack("<II", first, count | (OWN if own else 0)) for first, count, own in runs)


def decode_map(data: bytes) -> List[Run]:
    return [(first, n & ~OWN, bool(n & OWN)) for first, n in struct.iter_unpack("<II", data)]


def diff(old: BinaryIO, new: BinaryIO) -> Tuple[List[Run], List[int]]:
    """The runs that make the new system from the old one, and the new system's blocks that are the
    update's own. A block the update has already is not stored again."""
    def digests(f: BinaryIO) -> List[bytes]:
        out = []
        while True:
            b = f.read(BLOCK)
            if not b:
                return out
            if len(b) != BLOCK:
                raise ValueError("a system that is no whole number of blocks")
            out.append(hashlib.blake2b(b, digest_size=20).digest())

    before = digests(old)
    where: Dict[bytes, int] = {}
    for i, d in enumerate(before):
        where.setdefault(d, i)
    own: List[int] = []
    mine: Dict[bytes, int] = {}
    runs: List[Run] = []
    for i, d in enumerate(digests(new)):
        prev = runs[-1] if runs else None
        # The block behind the last one goes on with its run, wherever else it may also be.
        if prev and not prev[2] and prev[0] + prev[1] < len(before) and before[prev[0] + prev[1]] == d:
            block, is_own = prev[0] + prev[1], False
        elif d in where:
            block, is_own = where[d], False
        else:
            if d not in mine:
                mine[d] = len(own)
                own.append(i)
            block, is_own = mine[d], True
        if prev and prev[2] == is_own and prev[0] + prev[1] == block:
            runs[-1] = (prev[0], prev[1] + 1, is_own)
        else:
            runs.append((block, 1, is_own))
    return runs, own


def _info(name: str, size: int) -> tarfile.TarInfo:
    ti = tarfile.TarInfo(name)
    ti.size = size
    try:
        ti.mtime = int(os.environ.get("SOURCE_DATE_EPOCH", "0") or 0)
    except ValueError:
        ti.mtime = 0
    ti.mode = 0o644
    ti.uid = ti.gid = 0
    ti.uname = ti.gname = ""
    ti.type = tarfile.REGTYPE
    return ti


class Blocks(io.RawIOBase):
    """Some blocks of a file, one behind the other, as a file."""

    def __init__(self, f: BinaryIO, blocks: List[int]) -> None:
        self.f, self.blocks, self.at = f, blocks, 0

    def readable(self) -> bool:
        return True

    def readinto(self, out) -> int:
        first, skip = divmod(self.at, BLOCK)
        if first >= len(self.blocks) or not len(out):
            return 0
        n = 1
        while n * BLOCK < len(out) + skip and first + n < len(self.blocks) and \
                self.blocks[first + n] == self.blocks[first] + n:
            n += 1
        self.f.seek(self.blocks[first] * BLOCK + skip)
        got = self.f.read(min(len(out), n * BLOCK - skip))
        out[:len(got)] = got
        self.at += len(got)
        return len(got)


def write(out: str, fields: List[Tuple[str, object]], runs: List[Run], boot: Optional[BinaryIO],
          boot_size: int, blocks: BinaryIO, blocks_count: int) -> str:
    packed = encode_map(runs)
    blocks.seek(0) if blocks.seekable() else None
    tmp = out + ".tmp"
    # The blocks' SHA-256 stands in the manifest, before them: they are read twice.
    digest, size = sha256_stream(blocks)
    if size != blocks_count * BLOCK:
        raise ValueError("the blocks have %d bytes, not %d" % (size, blocks_count * BLOCK))
    fields = fields + [("root.map.sha256", hashlib.sha256(packed).hexdigest()), ("root.blocks.sha256", digest)]
    lines = ["# Thimsy Linux update file (linux/docs/update.md)", "format=%d" % FORMAT]
    lines += ["%s=%s" % (k, v) for k, v in fields if v not in ("", None)]
    for line in lines:
        if "\n" in line or "\r" in line:
            raise ValueError("%r cannot go in the manifest" % line)
    text = ("\n".join(lines) + "\n").encode("utf-8")
    try:
        with tarfile.open(tmp, "w", format=tarfile.USTAR_FORMAT) as tar:
            tar.addfile(_info("manifest", len(text)), io.BytesIO(text))
            tar.addfile(_info("root.map", len(packed)), io.BytesIO(packed))
            if boot is not None:
                boot.seek(0)
                tar.addfile(_info("boot.img", boot_size), boot)
            blocks.seek(0)
            tar.addfile(_info("root.blocks", size), blocks)
        os.replace(tmp, out)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)
    return text.decode("utf-8")


class _Own(io.BufferedReader):
    """Blocks as a buffered file that can go back to its start (the archive reads what the hash read)."""

    def __init__(self, f: BinaryIO, blocks: List[int]) -> None:
        self._raw = Blocks(f, blocks)
        super().__init__(self._raw, CHUNK)

    def seekable(self) -> bool:
        return True

    def seek(self, pos: int, whence: int = 0) -> int:
        if pos or whence:
            raise io.UnsupportedOperation("only back to the start")
        self.read()
        self._raw.at = 0
        return 0


def write_whole(out: str, fields: Dict[str, object], boot: str, root: str, max_boot: Optional[int] = None,
                max_root: Optional[int] = None) -> str:
    for key in ("device", "family", "layout"):
        if not ID_RE.match(str(fields.get(key) or "")):
            raise ValueError("--%s %r is not an id" % (key, fields.get(key)))
    if not fields.get("version"):
        raise ValueError("--version is required")
    with open(boot, "rb") as b, open(root, "rb") as r:
        boot_sha, boot_size = sha256_stream(b)
        root_sha, root_size = sha256_stream(r)
        for path, size, limit in ((boot, boot_size, max_boot), (root, root_size, max_root)):
            if size == 0:
                raise ValueError("%s is empty" % path)
            if limit is not None and size > limit:
                raise ValueError("%s is %d bytes; its entry holds %d" % (path, size, limit))
        if root_size % BLOCK:
            raise ValueError("%s is no whole number of %d byte blocks" % (root, BLOCK))
        n = root_size // BLOCK
        lines = [("kind", "whole")] + [(k, fields.get(k)) for k in
                                       ("layout", "device", "family", "version", "release", "commit", "loader")]
        lines += [("signature", "none"), ("root.size", root_size), ("root.sha256", root_sha),
                  ("boot.size", boot_size), ("boot.sha256", boot_sha)]
        r.seek(0)
        return write(out, lines, [(0, n, True)], b, boot_size, r, n)


def _open(path: str, want_whole: bool) -> Tuple[tarfile.TarFile, Dict[str, str], Dict[str, tarfile.TarInfo]]:
    tar = tarfile.open(path, "r:")
    members = tar.getmembers()
    if not members or members[0].name != "manifest":
        raise ValueError("%s: the first member is not the manifest" % path)
    f = tar.extractfile(members[0])
    assert f is not None
    kv = parse_manifest(f.read().decode("utf-8"))
    if kv.get("format") != str(FORMAT) or (want_whole and kv.get("kind") != "whole"):
        raise ValueError("%s is not a whole update file of format %d" % (path, FORMAT))
    return tar, kv, {m.name: m for m in members}


def write_step(out: str, old: str, new: str) -> Tuple[str, int, int]:
    """The step from one whole update file to another. Returns the manifest, the update's own blocks and
    all of them."""
    a, akv, am = _open(old, True)
    b, bkv, bm = _open(new, True)
    with a, b:
        for key in ("layout", "device", "family"):
            if akv[key] != bkv[key]:
                raise ValueError("the two files are for another %s: %s and %s" % (key, akv[key], bkv[key]))
        aroot, broot = a.extractfile(am["root.blocks"]), b.extractfile(bm["root.blocks"])
        assert aroot is not None and broot is not None
        runs, own = diff(aroot, broot)      # a whole file's blocks are the system, in order
        same_boot = akv["boot.sha256"] == bkv["boot.sha256"]
        lines = [("kind", "step")] + [(k, bkv.get(k)) for k in
                                      ("layout", "device", "family", "version", "release", "commit", "loader")]
        lines += [("signature", "none"), ("from.version", akv["version"]),
                  ("from.root.size", akv["root.size"]), ("from.root.sha256", akv["root.sha256"])]
        lines += [(k, bkv[k]) for k in ("root.size", "root.sha256", "boot.size", "boot.sha256")]
        boot = None if same_boot else b.extractfile(bm["boot.img"])
        blocks = _Own(broot, own)
        text = write(out, lines, runs, boot, int(bkv["boot.size"]), blocks, len(own))
        return text, len(own), int(bkv["root.size"]) // BLOCK


def rebuild(path: str, old: Optional[str], out: BinaryIO) -> str:
    """Writes the system the update file makes (from the old one, for a step); its SHA-256."""
    tar, kv, members = _open(path, False)
    with tar:
        m, blocks = tar.extractfile(members["root.map"]), tar.extractfile(members["root.blocks"])
        assert m is not None and blocks is not None
        h = hashlib.sha256()
        base = open(old, "rb") if old else None
        try:
            for first, count, own in decode_map(m.read()):
                src = blocks if own else base
                if src is None:
                    raise ValueError("a step needs the old system")
                src.seek(first * BLOCK)
                left = count * BLOCK
                while left:
                    b = src.read(min(left, CHUNK))
                    if not b:
                        raise ValueError("a run past the end")
                    h.update(b)
                    out.write(b)
                    left -= len(b)
        finally:
            if base:
                base.close()
        return h.hexdigest()


def file_name(kv: Dict[str, str]) -> str:
    if kv["kind"] == "whole":
        return "thimsy-linux-%s-full-%s.update.tar" % (kv["version"], kv["device"])
    return "thimsy-linux-%s-to-%s-%s.update.tar" % (kv["from.version"], kv["version"], kv["device"])


def read(path: str) -> Tuple[Dict[str, str], List[str]]:
    """The manifest and the problems found (an empty list: the file is whole)."""
    problems: List[str] = []
    try:
        tar, kv, members = _open(path, False)
    except ValueError as e:
        return {}, [str(e)]
    with tar:
        whole = kv.get("kind") == "whole"
        for member, key in (("root.map", "root.map"), ("root.blocks", "root.blocks"), ("boot.img", "boot")):
            m = members.get(member)
            if m is None:
                if member != "boot.img" or whole:
                    problems.append("no member %s" % member)
                continue
            data = tar.extractfile(m)
            assert data is not None
            digest, size = sha256_stream(data)
            if key == "boot" and str(size) != kv.get("boot.size"):
                problems.append("boot.img is not the manifest's size")
            if digest != kv.get(key + ".sha256"):
                problems.append("%s does not match its SHA-256" % member)
        if "root.map" in members and "root.blocks" in members:
            m2 = tar.extractfile(members["root.map"])
            assert m2 is not None
            runs = decode_map(m2.read())
            own, old = members["root.blocks"].size // BLOCK, int(kv.get("from.root.size", "0")) // BLOCK
            if sum(n for _f, n, _o in runs) * BLOCK != int(kv.get("root.size", "0")):
                problems.append("the block map does not cover the system once")
            if any(first + n > (own if is_own else old) for first, n, is_own in runs):
                problems.append("a run of the block map lies outside")
    return kv, problems


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    w = sub.add_parser("whole")
    for name in ("device", "family", "layout", "version", "boot", "root"):
        w.add_argument("--" + name, required=True)
    for name in ("release", "commit", "loader"):
        w.add_argument("--" + name, default="")
    w.add_argument("--max-boot", type=int)
    w.add_argument("--max-root", type=int)
    w.add_argument("-o", "--out", required=True)
    s = sub.add_parser("step")
    s.add_argument("--from", dest="old", required=True)
    s.add_argument("--to", dest="new", required=True)
    s.add_argument("-o", "--out", required=True)
    for name in ("read", "name"):
        sub.add_parser(name).add_argument("file")
    a = ap.parse_args(argv)
    try:
        if a.cmd == "whole":
            fields = {k: getattr(a, k) for k in ("device", "family", "layout", "version", "release", "commit", "loader")}
            write_whole(a.out, fields, a.boot, a.root, a.max_boot, a.max_root)
            return 0
        if a.cmd == "step":
            _text, own, blocks = write_step(a.out, a.old, a.new)
            print("%d of %d blocks (%d %%) are new" % (own, blocks, 100 * own // max(blocks, 1)))
            return 0
        kv, problems = read(a.file)
        if a.cmd == "name" and not problems:
            print(file_name(kv))
            return 0
    except (OSError, tarfile.TarError, ValueError) as e:
        print("mkupdate: %s" % e, file=sys.stderr)
        return 1
    for k in sorted(kv):
        print("%s=%s" % (k, kv[k]))
    for p in problems:
        print("mkupdate: %s: %s" % (a.file, p), file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
