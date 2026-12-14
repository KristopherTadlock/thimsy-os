#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fills the package hash files' placeholders from a first download (W40-A4).

Usage:
  pin_hashes.py --dl DIR [--build DIR] [--package NAME ...] [--check] [-n]

A hash file's "# sha256  <hash>  <file>" line is a file whose hash waits for
its first download (lint_packages.py reports it as pending). This tool finds
each such file and writes its line as "sha256  <hex>  <file>":
- a download (a name with no "/" in it): <DL_DIR>/<package>/<file>, Buildroot's
  download folder layout, or <DL_DIR>/<file>;
- a licence file (a path inside the source): <BUILD_DIR>/<package>-<version>/<file>,
  Buildroot's output/build after the package's extract step. A package folder's
  hash file takes the one <package>-* folder there is, not counting the folders
  of a package whose name starts with "<package>-" (retroarch-assets-<version>
  is not retroarch's); a version folder's hash file takes <package>-<that
  version>.
A file not found stays a placeholder. When a hash file has none left, its
"TODO(G10)" comment paragraph, which says the hashes wait for a download, gives
way to a line that says when they were hashed; a file with some left keeps it,
and the tool says so (its wording is then the editor's to fix).

--check also hashes every file that already has a sha256 line and is found,
and fails on a mismatch. -n prints what would change and writes nothing.

Exit status: 0 done, 1 a mismatch (--check), 2 usage.
Standard library only; Python 3.8 and later.
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import re
import sys
from pathlib import Path
from typing import Iterable, List, Optional, Tuple

LINUX = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))

import lint_packages as lp  # noqa: E402

PINNED_RE = re.compile(r"^sha256\s+([0-9a-f]{64})\s+(\S+)\s*$")


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def build_dirs(name: str, build: Path, names: Iterable[str] = ()) -> List[Path]:
    """BUILD's <name>-<version> folders. A package of NAMES whose own name starts with "<name>-"
    has folders the same pattern takes (retroarch-assets-1.2 beside retroarch-1.22.2); those are
    left out, or a package with such a neighbour would never have just one folder."""
    longer = tuple(n + "-" for n in names if n.startswith(name + "-"))
    return sorted(p for p in build.glob(name + "-*")
                  if p.is_dir() and not (longer and p.name.startswith(longer)))


def locate(name: str, version: Optional[str], fname: str,
           dl: Path, build: Optional[Path], names: Iterable[str] = ()) -> Optional[Path]:
    """Where the first download put fname, or None. NAMES: every package's name (build_dirs)."""
    if "/" not in fname:
        for p in (dl / name / fname, dl / fname):
            if p.is_file():
                return p
        if build is None:
            return None
    if build is None:
        return None
    if version is not None:
        dirs = [build / ("%s-%s" % (name, version))]
    else:
        dirs = build_dirs(name, build, names)
        if len(dirs) != 1:
            return None
    p = dirs[0] / fname
    return p if p.is_file() else None


def drop_todo(lines: List[str], today: str) -> List[str]:
    """The lines with the comment paragraph that starts at a TODO(G10) line replaced by
    one that says when the files were hashed."""
    out: List[str] = []
    skipping = False
    for line in lines:
        s = line.strip()
        if not skipping and s.startswith("#") and "TODO(G10)" in s:
            skipping = True
            out.append("# Hashed from the downloads on %s (linux/tools/pin_hashes.py)." % today)
            continue
        if skipping and s.startswith("#"):
            continue
        skipping = False
        out.append(line)
    return out


def pin_file(path: Path, name: str, version: Optional[str], dl: Path, build: Optional[Path],
             check: bool, today: str,
             names: Iterable[str] = ()) -> Tuple[List[str], List[str], List[str], str]:
    """(pinned, left, mismatches, new text) for one hash file. NAMES: every package's name."""
    text = path.read_text(encoding="utf-8")
    pinned: List[str] = []
    left: List[str] = []
    bad: List[str] = []
    lines = text.split("\n")
    for i, line in enumerate(lines):
        mo = lp.PLACEHOLDER_RE.match(line)
        if mo:
            fname = mo.group(1)
            found = locate(name, version, fname, dl, build, names)
            if found is None:
                left.append(fname)
            else:
                lines[i] = "sha256  %s  %s" % (sha256(found), fname)
                pinned.append(fname)
            continue
        mo = PINNED_RE.match(line.strip())
        if check and mo:
            found = locate(name, version, mo.group(2), dl, build, names)
            if found is not None and sha256(found) != mo.group(1):
                bad.append(mo.group(2))
    if pinned and not left:
        lines = drop_todo(lines, today)
    return pinned, left, bad, "\n".join(lines)


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--dl", type=Path, required=True, help="Buildroot's download folder (DL_DIR)")
    ap.add_argument("--build", type=Path, help="Buildroot's output/build, for licence files")
    ap.add_argument("--package", action="append", default=[], help="only this package (repeatable)")
    ap.add_argument("--check", action="store_true", help="also verify the hashes already pinned")
    ap.add_argument("-n", "--dry-run", action="store_true")
    ap.add_argument("--linux", type=Path, default=LINUX, help=argparse.SUPPRESS)
    args = ap.parse_args(argv)
    if not args.dl.is_dir():
        print("pin_hashes: %s is not a folder" % args.dl, file=sys.stderr)
        return 2
    status = 0
    today = datetime.date.today().isoformat()
    dirs = lp.package_dirs(args.linux)
    names = [d.name for d in dirs]
    for d in dirs:
        name = d.name
        if args.package and name not in args.package:
            continue
        for path in lp.hash_files(d, name):
            version = None if path.parent == d else path.parent.name
            pinned, left, bad, new = pin_file(path, name, version, args.dl, args.build,
                                               args.check, today, names)
            rel = path.relative_to(args.linux).as_posix()
            for f in bad:
                print("%s: %s does not match its pinned hash" % (rel, f), file=sys.stderr)
                status = 1
            if pinned:
                print("%s: pinned %s%s" % (rel, ", ".join(pinned),
                                          "; still waiting: " + ", ".join(left) if left else ""))
                if left and "TODO(G10)" in new:
                    print("%s: some files still wait, so its TODO(G10) comment stays: "
                          "check its wording" % rel)
                if not args.dry_run:
                    path.write_text(new, encoding="utf-8")
    return status


if __name__ == "__main__":
    sys.exit(main())
