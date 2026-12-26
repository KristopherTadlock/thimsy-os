#!/usr/bin/env python3
"""Checks that a hardware target's kernel or U-Boot patches apply as Buildroot applies them.

Usage:
  kernel_patches.py list TARGET [--package linux|uboot]
  kernel_patches.py check TARGET [--package linux|uboot] [--tarball FILE | --dl DIR]

Buildroot 2026.08.2 applies a package's patches with `patch -F0 -g0 -p1 -t -N`
(support/scripts/apply-patches.sh): no fuzz at all. A patch that applies with
fuzz under plain `patch` stops the build at its patch step, hours in. This tool
applies the target's whole series, in Buildroot's order, to the files it touches
taken from the pinned tarball, with exactly those options (BUILD-12):

  1. BR2_GLOBAL_PATCH_DIR's folders: <dir>/<pkg>/<version>/*.patch when that
     folder exists, else <dir>/<pkg>/*.patch (pkg-generic.mk's patch step);
  2. BR2_LINUX_KERNEL_PATCH / BR2_TARGET_UBOOT_PATCH in order: a folder's
     *.patch in C-locale order (Buildroot exports LC_ALL=C), a file itself.

Buildroot's own patches for the package (its linux/ and boot/uboot/ folders hold
none that apply here) are not read. The tarball is linux-<version>.tar.xz or
u-boot-<version>.tar.bz2 from --tarball, else from --dl (Buildroot's download
folder, default $THIMSY_WORK/dl/<pkg>/); its sha256 must match the line for it in
gpl/patches/<pkg>/<version>/<pkg>.hash when there is one. Needs GNU patch on PATH.

Exit status: 0 every patch applies at zero fuzz, 1 one or more do not, 2 usage,
a missing tarball, a hash that differs, a patch that cannot be read or no GNU patch.
Standard library only; Python 3.8 and later.
"""
from __future__ import annotations

import argparse
import os
import re
import sys
from pathlib import Path
from typing import List, Optional, Tuple

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE / "thimsy-import"))

import defconfig  # noqa: E402
from thimsy_import import refresh  # noqa: E402

PACKAGES = {
    # package: (version symbol, patch symbol, tarball name)
    "linux": ("BR2_LINUX_KERNEL_CUSTOM_VERSION_VALUE", "BR2_LINUX_KERNEL_PATCH", "linux-{v}.tar.xz"),
    "uboot": ("BR2_TARGET_UBOOT_CUSTOM_VERSION_VALUE", "BR2_TARGET_UBOOT_PATCH", "u-boot-{v}.tar.bz2"),
}


class UsageError(Exception):
    pass


def _ext(value: Optional[str], linux: Path) -> List[Path]:
    return [linux / p for p in defconfig.ext_paths(value)]


def series(target: str, package: str, linux: Path = LINUX) -> Tuple[str, List[Path]]:
    """(version, patch files in Buildroot's order) for TARGET's PACKAGE."""
    tree = defconfig.Tree(linux)
    if target not in tree.targets:
        raise UsageError("unknown target %s" % target)
    m = tree.merge(target)
    vsym, psym, _tar = PACKAGES[package]
    version = (m.value(vsym) or "").strip('"')
    if not version:
        raise UsageError("%s sets no %s" % (target, vsym))
    out: List[Path] = []
    for d in _ext(m.value("BR2_GLOBAL_PATCH_DIR"), linux):
        base = d / package
        pick = base / version if (base / version).is_dir() else base
        if pick.is_dir():
            out += refresh.series_dirs_patches([pick])
    out += refresh.series_dirs_patches(_ext(m.value(psym), linux))
    return version, out


def pinned_sha256(linux: Path, package: str, version: str, name: str) -> Optional[str]:
    f = linux / "gpl" / "patches" / package / version / ("%s.hash" % package)
    if not f.is_file():
        return None
    for line in f.read_text(encoding="utf-8").splitlines():
        mo = re.match(r"^sha256\s+([0-9a-f]{64})\s+(\S+)\s*$", line)
        if mo and mo.group(2) == name:
            return mo.group(1)
    return None


def find_tarball(args, package: str, name: str) -> Path:
    if args.tarball:
        return Path(args.tarball)
    dl = args.dl or (os.path.join(os.environ["THIMSY_WORK"], "dl") if os.environ.get("THIMSY_WORK") else None)
    if not dl:
        raise UsageError("give --tarball or --dl (or set THIMSY_WORK)")
    for p in (Path(dl) / package / name, Path(dl) / name):
        if p.is_file():
            return p
    raise UsageError("%s is not in %s/%s/" % (name, dl, package))


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("command", choices=("list", "check"))
    ap.add_argument("target")
    ap.add_argument("--package", choices=sorted(PACKAGES), default="linux")
    ap.add_argument("--tarball", help="the package's pinned tarball")
    ap.add_argument("--dl", help="Buildroot's download folder (default $THIMSY_WORK/dl)")
    ap.add_argument("--linux", type=Path, default=LINUX, help=argparse.SUPPRESS)
    args = ap.parse_args(argv)
    try:
        version, patches = series(args.target, args.package, args.linux)
        if args.command == "list":
            for p in patches:
                print(p.relative_to(args.linux).as_posix())
            return 0
        name = PACKAGES[args.package][2].format(v=version)
        tarball = find_tarball(args, args.package, name)
        if not tarball.is_file():
            raise UsageError("%s is not a file" % tarball)
        if tarball.name != name:
            raise UsageError("%s is not %s" % (tarball.name, name))
        want = pinned_sha256(args.linux, args.package, version, name)
        if want is not None:
            got = refresh.sha256_of(tarball)
            if got != want:
                raise UsageError("%s: sha256 %s, the pinned hash is %s" % (name, got, want))
        say = lambda s: print(s.replace(args.linux.as_posix() + "/", "")) # noqa: E731
        failed = refresh.check_series(patches, tarball, refresh.environ_patch_cmd(), say=say)
    except (UsageError, FileNotFoundError, refresh.ImportError_) as e:
        print("kernel_patches: %s" % e, file=sys.stderr)
        return 2
    print("%s %s %s: %d patch(es), %d fail at -F0 -g0 -p1 -t -N" % (args.target, args.package, version,
                                                                    len(patches), failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
