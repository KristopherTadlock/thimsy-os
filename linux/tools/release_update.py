#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""The update files of a release (linux/docs/update.md, "Files of a release").

  release_update.py make --new NEW-full.update.tar [--old OLD-full.update.tar] [--updater PROGRAM]
                         [--all-programs-changed] -o DIR
  release_update.py record NEW-full.update.tar

A release has two files for each handheld: the whole system, which the image build makes, and the step
from the release before, which this makes. "make" checks that --old is the file that was published last
(linux/releases/<device>.json has its SHA-256), writes the step into DIR, puts the new system together
from the old one and the step, and compares it with the new one byte for byte: here and, with --updater
(thimsy-update built for this computer), with the program the handheld has. Where more than half of the
system changed, a step saves nobody much: none is made. A handheld's first release has none either.

It prints the programs the step carries (linux/docs/programs.md, 6.1). When every program both releases
have is another file than before, it stops unless --all-programs-changed says that this is meant: a
program that did not change must come out of the build as the same bytes, and here something of the date
or the commit went into all of them.

"record" adds a published release to linux/releases/<device>.json; commit that with the release.

Python 3.8+, standard library only.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tarfile
import tempfile
from typing import Any, Dict, List, Optional

LINUX = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(LINUX, "src", "thimsy-update", "tools"))
import mkupdate  # noqa: E402

RELEASES = os.path.join(LINUX, "releases")
MOST_OWN = 0.5   # of the system's blocks, for a step


def whole(path: str) -> Dict[str, str]:
    """The manifest of a whole update file with nothing wrong in it."""
    kv, problems = mkupdate.read(path)
    if not problems and kv.get("kind") != "whole":
        problems = ["it is no whole update file"]
    if problems:
        raise ValueError("%s: %s" % (path, "; ".join(problems)))
    return kv


def releases_of(device: str, folder: str) -> List[Dict[str, Any]]:
    path = os.path.join(folder, device + ".json")
    if not os.path.isfile(path):
        return []
    with open(path, encoding="utf-8") as f:
        return json.load(f)["releases"]


def file_sha256(path: str) -> str:
    with open(path, "rb") as f:
        return mkupdate.sha256_stream(f)[0]


def same(a: str, b: str) -> bool:
    with open(a, "rb") as x, open(b, "rb") as y:
        while True:
            p, q = x.read(1 << 20), y.read(1 << 20)
            if p != q:
                return False
            if not p:
                return True


def prove(step: str, old: str, new: str, updater: Optional[str]) -> None:
    """The step on the old system gives the new one, byte for byte, and with the old programs all the new ones."""
    problems = mkupdate.read(step)[1]
    if problems:
        raise ValueError("%s: %s" % (step, "; ".join(problems)))
    had = {(p["folder"], p["file"]) for p in programs_of(old).values()}
    with tarfile.open(step, "r:") as tar:
        carried = set(tar.getnames())
    for p in programs_of(new).values():
        if (p["folder"], p["file"]) not in had and "programs/%s/%s" % (p["folder"], p["file"]) not in carried:
            raise ValueError("%s lacks the program %s" % (step, p["id"]))
    with tempfile.TemporaryDirectory(dir=os.path.dirname(os.path.abspath(step))) as tmp:
        parts = {n: os.path.join(tmp, n) for n in ("old", "new", "made")}
        for name, path in (("old", old), ("new", new)):
            with open(parts[name], "wb") as out:
                mkupdate.rebuild(path, None, out)
        with open(parts["made"], "wb") as out:
            mkupdate.rebuild(step, parts["old"], out)
        if not same(parts["made"], parts["new"]):
            raise ValueError("%s does not give the new system" % step)
        if updater:
            os.unlink(parts["made"])
            r = subprocess.run([updater, "rebuild", step, parts["old"], parts["made"]])
            if r.returncode != 0 or not same(parts["made"], parts["new"]):
                raise ValueError("%s does not give the new system with %s" % (step, updater))


def programs_of(path: str) -> Dict[str, Dict[str, Any]]:
    """The programs of an update file's list, by id."""
    tar, _kv, members = mkupdate._open(path, False)
    with tar:
        listed = mkupdate.list_of(tar, members)
    return {p["id"]: p for p in mkupdate.parse_list(listed).values()} if listed else {}


def programs_changed(old: str, new: str, all_may: bool) -> List[Dict[str, Any]]:
    """What the step has to carry: the new list's programs that the old one does not have as they are."""
    a, b = programs_of(old), programs_of(new)
    same_id = [i for i in b if i in a]
    if same_id and all(b[i]["file"] != a[i]["file"] for i in same_id) and not all_may:
        raise ValueError("all %d programs changed since the release before. A build that puts its date or commit into "
                         "them does that; if it is meant, say --all-programs-changed" % len(same_id))
    had = {(p["folder"], p["file"]) for p in a.values()}
    return [p for p in b.values() if (p["folder"], p["file"]) not in had]


def make(new: str, old: Optional[str], out: str, updater: Optional[str] = None, folder: str = RELEASES,
         all_programs: bool = False) -> Optional[str]:
    """The step file's path, or None when the release has none."""
    kv = whole(new)
    before = releases_of(kv["device"], folder)
    if not before:
        if old:
            raise ValueError("no release of %s is recorded in %s: there is nothing to start from" % (kv["device"], folder))
        print("%s: the first release; the whole file is its only one" % kv["device"])
        return None
    last = before[-1]
    if not old:
        raise ValueError("--old is needed: %s, the release before" % last["file"])
    if file_sha256(old) != last["sha256"]:
        raise ValueError("%s is not the file published last (%s, sha256 %s)" % (old, last["file"], last["sha256"]))
    okv = whole(old)
    if okv["version"] == kv["version"]:
        raise ValueError("both files are version %s" % kv["version"])
    programs = programs_changed(old, new, all_programs)
    os.makedirs(out, exist_ok=True)
    tmp = os.path.join(out, "step.partial")
    try:
        text, own, blocks = mkupdate.write_step(tmp, old, new)
        if own > blocks * MOST_OWN:
            print("%s: %d of %d blocks are new: no step from %s" % (kv["device"], own, blocks, okv["version"]))
            return None
        prove(tmp, old, new, updater)
        path = os.path.join(out, mkupdate.file_name(mkupdate.parse_manifest(text)))
        os.replace(tmp, path)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)
    print("%s: %d of %d blocks are new, %.1f MB; the whole file has %.1f MB" %
          (path, own, blocks, os.path.getsize(path) / 1e6, os.path.getsize(new) / 1e6))
    for p in programs:
        print("  %-28s %8.1f MB  %s" % (p["id"], p["size"] / 1e6, p.get("version", "")))
    if programs_of(new):
        print("  %d of %d programs are in it, %.1f MB" % (len(programs), len(programs_of(new)), sum(p["size"] for p in programs) / 1e6))
    if not updater:
        print("not tried with thimsy-update itself (--updater)")
    return path


def record(new: str, folder: str = RELEASES) -> str:
    kv = whole(new)
    if not re.match(r"^[a-z0-9][a-z0-9-]*$", kv["device"]):
        raise ValueError("%r is no device id" % kv["device"])
    releases = releases_of(kv["device"], folder)
    if any(r["version"] == kv["version"] for r in releases):
        raise ValueError("%s %s is recorded already" % (kv["device"], kv["version"]))
    releases.append({"version": kv["version"], "file": mkupdate.file_name(kv), "size": os.path.getsize(new),
                     "sha256": file_sha256(new)})
    path = os.path.join(folder, kv["device"] + ".json")
    with open(path + ".tmp", "w", encoding="utf-8", newline="\n") as f:
        json.dump({"device": kv["device"], "releases": releases}, f, indent=2)
        f.write("\n")
    os.replace(path + ".tmp", path)
    return path


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    m = sub.add_parser("make")
    m.add_argument("--new", required=True)
    m.add_argument("--old")
    m.add_argument("--updater", help="thimsy-update, built for this computer")
    m.add_argument("--all-programs-changed", action="store_true", help="it is meant that no program is as it was")
    m.add_argument("-o", "--out", required=True)
    sub.add_parser("record").add_argument("new")
    a = ap.parse_args(argv)
    try:
        if a.cmd == "make":
            make(a.new, a.old, a.out, a.updater, all_programs=a.all_programs_changed)
        else:
            print(record(a.new))
    except (OSError, ValueError) as e:
        print("release_update: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
