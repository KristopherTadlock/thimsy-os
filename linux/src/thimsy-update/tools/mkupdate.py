#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""Write a Thimsy Linux update file (linux/docs/update.md, "The update file").

  mkupdate.py --device ID --family NAME --version V [--release TEXT] [--commit SHA]
              [--uboot u-boot.itb] --boot boot.img --root rootfs.erofs
              [--max-uboot BYTES] [--max-boot BYTES] [--max-root BYTES] -o OUT.update.tar
  mkupdate.py --read FILE      print the manifest of an update file and check every image

A POSIX ustar archive whose first member is "manifest" (key=value lines), then uboot.itb (when
given), boot.img and root.erofs, stored as they are. Deterministic: the members' times are
SOURCE_DATE_EPOCH (else 0), owner 0, mode 0644, so a rebuild gives the same bytes. Each image is
checked against its entry's size (--max-*, from genimage.cfg) so a file that would not fit is never
published. thimsy-update (rust/crates/thimsy-update, update_file.rs) reads the same format.

Python 3.8+, standard library only.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import os
import re
import sys
import tarfile
from typing import Dict, List, Optional, Tuple

FORMAT = 1
IMAGES = (("uboot", "uboot.itb"), ("boot", "boot.img"), ("root", "root.erofs"))
CHUNK = 1 << 20
ID_RE = re.compile(r"^[a-z0-9][a-z0-9._-]*$")


def sha256_file(path: str) -> Tuple[str, int]:
    h = hashlib.sha256()
    size = 0
    with open(path, "rb") as f:
        while True:
            b = f.read(CHUNK)
            if not b:
                break
            h.update(b)
            size += len(b)
    return h.hexdigest(), size


def manifest_text(fields: Dict[str, str], images: List[Tuple[str, str, int, str]]) -> str:
    lines = ["# Thimsy Linux update file (linux/docs/update.md)", "format=%d" % FORMAT]
    for key in ("device", "family", "version", "release", "commit"):
        if fields.get(key):
            lines.append("%s=%s" % (key, fields[key]))
    lines.append("signature=none")
    for name, member, size, digest in images:
        lines.append("image.%s.file=%s" % (name, member))
        lines.append("image.%s.size=%d" % (name, size))
        lines.append("image.%s.sha256=%s" % (name, digest))
    return "\n".join(lines) + "\n"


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


def _info(name: str, size: int, mtime: int) -> tarfile.TarInfo:
    ti = tarfile.TarInfo(name)
    ti.size = size
    ti.mtime = mtime
    ti.mode = 0o644
    ti.uid = ti.gid = 0
    ti.uname = ti.gname = ""
    ti.type = tarfile.REGTYPE
    return ti


def write(out: str, fields: Dict[str, str], paths: Dict[str, Optional[str]],
          limits: Dict[str, Optional[int]], mtime: int) -> str:
    for key in ("device", "family", "version"):
        if not fields.get(key):
            raise ValueError("--%s is required" % key)
    for key in ("device", "family"):
        if not ID_RE.match(fields[key]):
            raise ValueError("--%s %r is not an id" % (key, fields[key]))
    for key, value in fields.items():
        if "\n" in (value or "") or "\r" in (value or ""):
            raise ValueError("--%s %r cannot go in the manifest" % (key, value))
    images: List[Tuple[str, str, int, str]] = []
    for name, member in IMAGES:
        path = paths.get(name)
        if not path:
            if name == "uboot":
                continue
            raise ValueError("--%s is required" % name)
        digest, size = sha256_file(path)
        if size == 0:
            raise ValueError("%s is empty" % path)
        limit = limits.get(name)
        if limit is not None and size > limit:
            raise ValueError("%s is %d bytes; the %s entry holds %d" % (path, size, name, limit))
        images.append((name, member, size, digest))
    text = manifest_text(fields, images).encode("utf-8")
    tmp = out + ".tmp"
    with tarfile.open(tmp, "w", format=tarfile.USTAR_FORMAT) as tar:
        tar.addfile(_info("manifest", len(text), mtime), io.BytesIO(text))
        for name, member, size, _ in images:
            with open(paths[name], "rb") as f:  # type: ignore[arg-type]
                tar.addfile(_info(member, size, mtime), f)
    os.replace(tmp, out)
    return text.decode("utf-8")


def read(path: str) -> Tuple[Dict[str, str], List[str]]:
    """The manifest and the problems found (an empty list: the file is whole)."""
    problems: List[str] = []
    with tarfile.open(path, "r:") as tar:
        members = tar.getmembers()
        if not members or members[0].name != "manifest":
            return {}, ["the first member is not the manifest"]
        f = tar.extractfile(members[0])
        assert f is not None
        kv = parse_manifest(f.read().decode("utf-8"))
        if kv.get("format") != str(FORMAT):
            problems.append("format %r is not %d" % (kv.get("format"), FORMAT))
        by_name = {m.name: m for m in members}
        for name, _ in IMAGES:
            member = kv.get("image.%s.file" % name)
            if not member:
                if name != "uboot":
                    problems.append("no %s image" % name)
                continue
            m = by_name.get(member)
            if m is None:
                problems.append("no member %s" % member)
                continue
            if str(m.size) != kv.get("image.%s.size" % name):
                problems.append("%s is not the manifest's size" % member)
            data = tar.extractfile(m)
            assert data is not None
            h = hashlib.sha256()
            while True:
                b = data.read(CHUNK)
                if not b:
                    break
                h.update(b)
            if h.hexdigest() != kv.get("image.%s.sha256" % name):
                problems.append("%s does not match its SHA-256" % member)
    return kv, problems


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--read", metavar="FILE")
    ap.add_argument("--device")
    ap.add_argument("--family")
    ap.add_argument("--version")
    ap.add_argument("--release", default="")
    ap.add_argument("--commit", default="")
    for name, _ in IMAGES:
        ap.add_argument("--" + name)
        ap.add_argument("--max-" + name, type=int)
    ap.add_argument("-o", "--out")
    a = ap.parse_args(argv)
    if a.read:
        try:
            kv, problems = read(a.read)
        except (OSError, tarfile.TarError, ValueError) as e:
            print("mkupdate: %s: %s" % (a.read, e), file=sys.stderr)
            return 1
        for k in sorted(kv):
            print("%s=%s" % (k, kv[k]))
        for p in problems:
            print("mkupdate: %s: %s" % (a.read, p), file=sys.stderr)
        return 1 if problems else 0
    if not a.out:
        ap.error("-o is required")
    try:
        mtime = int(os.environ.get("SOURCE_DATE_EPOCH", "0") or 0)
    except ValueError:
        mtime = 0
    fields = {"device": a.device or "", "family": a.family or "", "version": a.version or "",
              "release": a.release, "commit": a.commit}
    paths = {name: getattr(a, name) for name, _ in IMAGES}
    limits = {name: getattr(a, "max_" + name) for name, _ in IMAGES}
    try:
        write(a.out, fields, paths, limits, mtime)
    except (OSError, ValueError) as e:
        print("mkupdate: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
