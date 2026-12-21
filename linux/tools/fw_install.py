#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Installs a family's firmware.json files into a hardware pack (package/thimsy-firmware, BUILD-14).

Usage:
  fw_install.py install --doc FIRMWARE_JSON --tag TAG --tree DIR --dl DIR --dest DIR
  fw_install.py check --doc FIRMWARE_JSON

install puts every file the document lists under DEST (the pack's /lib/firmware), by
thimsy_import/fwinstall.py's plan: a linux-firmware file from TREE (the unpacked
linux-firmware tarball, whose tag must be TAG, the document's), a file of ROCKNIX's from
DL (Buildroot's download folder for the package), a link whose target is listed as a
relative symbolic link. Files are written 0644, folders 0755; an existing file or link at a
path is replaced. A missing source, a folder in a file's place or a link that does not
reach an installed file stops it with the path.

check prints what install would do, or every reason it cannot (exit 1).

Exit status: 0 done, 1 the document cannot be installed or a file is missing, 2 usage.
Standard library only; Python 3.8 and later.
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "thimsy-import"))

from thimsy_import import fwinstall  # noqa: E402


class InstallError(Exception):
    pass


def load(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def _place(dest: Path, rel: str) -> Path:
    out = dest.joinpath(*rel.split("/"))
    if out.is_dir() and not out.is_symlink():
        raise InstallError("%s: a folder is in the way" % rel)
    if out.is_symlink() or out.exists():
        out.unlink()
    out.parent.mkdir(parents=True, exist_ok=True)
    return out


def install(doc: dict, tag: str, tree: Path, dl: Path, dest: Path) -> fwinstall.Plan:
    """Install DOC's files under DEST; returns the plan it followed."""
    try:
        plan = fwinstall.plan(doc)
    except ValueError as e:
        raise InstallError(str(e))
    if plan.tag != tag:
        raise InstallError("firmware.json is for linux-firmware %s, the package unpacked %s" % (plan.tag, tag))
    for rel, kind, ref in plan.files:
        src = (tree.joinpath(*ref.split("/")) if kind == "tree" else dl / ref)
        if not src.is_file():
            raise InstallError("%s: its source %s is missing" % (rel, src))
    dest.mkdir(parents=True, exist_ok=True)
    for rel, kind, ref in plan.files:
        src = (tree.joinpath(*ref.split("/")) if kind == "tree" else dl / ref)
        out = _place(dest, rel)
        shutil.copyfile(str(src), str(out))
        os.chmod(str(out), 0o644)
    for rel, target in plan.links:
        out = _place(dest, rel)
        os.symlink(target, str(out))
    for rel, _target in plan.links:
        real = os.path.realpath(str(dest.joinpath(*rel.split("/"))))
        root = os.path.realpath(str(dest))
        if not os.path.isfile(real) or os.path.commonpath([real, root]) != root:
            raise InstallError("%s: the link does not reach an installed file" % rel)
    for d, _dirs, _files in os.walk(str(dest)):
        os.chmod(d, 0o755)
    return plan


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd")
    i = sub.add_parser("install")
    i.add_argument("--doc", type=Path, required=True)
    i.add_argument("--tag", required=True)
    i.add_argument("--tree", type=Path, required=True)
    i.add_argument("--dl", type=Path, required=True)
    i.add_argument("--dest", type=Path, required=True)
    c = sub.add_parser("check")
    c.add_argument("--doc", type=Path, required=True)
    args = ap.parse_args(argv)
    if args.cmd is None:
        ap.print_usage(sys.stderr)
        return 2
    doc = load(args.doc)
    if args.cmd == "check":
        bad = fwinstall.problems(doc)
        if bad:
            for b in bad:
                print("fw_install: %s" % b, file=sys.stderr)
            return 1
        plan = fwinstall.plan(doc)
        print("fw_install: %s: linux-firmware %s, %d files (%d from the tarball), %d links"
              % (args.doc, plan.tag, len(plan.files), sum(1 for f in plan.files if f[1] == "tree"),
                 len(plan.links)))
        return 0
    try:
        plan = install(doc, args.tag, args.tree, args.dl, args.dest)
    except InstallError as e:
        print("fw_install: %s" % e, file=sys.stderr)
        return 1
    print("fw_install: %d files and %d links in %s" % (len(plan.files), len(plan.links), args.dest))
    return 0


if __name__ == "__main__":
    sys.exit(main())
