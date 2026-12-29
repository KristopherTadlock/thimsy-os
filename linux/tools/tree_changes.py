#!/usr/bin/env python3
"""Which packages an output tree must build again.

Buildroot builds a package once per version. A changed patch, recipe or file of
ours under the same version (RetroArch's presets, YabaSanshiro's fork patches,
the kernel's patches, an edit of linux/src at the same commit) is never taken
up by an output tree that already built it. linux/build.sh runs this before a
build: it writes what every package of ours is made from (--out) and prints
the packages whose inputs differ from what the tree was last built with
(--old, the copy build.sh keeps in the tree), one per line. build.sh cleans
those and what depends on them; Buildroot then builds them again.

A package's inputs: its folder in package/ or gpl/package/, its patches in
gpl/patches/, every path of this tree its recipe names, and the build.sh
tarballs it unpacks. A folder in package/ without a recipe (mesa3d), or one in
gpl/patches/ alone, holds our patches for Buildroot's own package. What external.mk adds to the
options of a package of Buildroot's (LIBXML2_CONF_OPTS) is that package's too. The kernel, U-Boot and
BusyBox are Buildroot's too, with our patches, device trees and configuration files.
Buildroot follows the last by file time only: one changed while a build runs is older
than what that build makes from its copy of the tree, and would never be taken up.

--archives FILE has a line NAME=DIR for each git archive tarball (its content
is DIR at --commit) or NAME=sha256:HEX for one made another way. --buildroot is kept
in the record for build.sh, which does not go on in the tree of another version.

Exit codes: 0 ok; 2 usage or input error. Python 3.8+, standard library only.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
OUR_PATH = re.compile(r"\$\(BR2_EXTERNAL_THIMSY_PATH\)/([\w./+-]+)")
# external.mk's own words on a package of Buildroot's: LIBXML2_CONF_OPTS += --without-icu.
OPTIONS = re.compile(r"(?m)^([A-Z][A-Z0-9_]*)_CONF_(?:OPTS|ENV) *[:+?]?=.*$")
# Marks the digest of a package whose recipe is Buildroot's: it is still there when our folder goes.
BUILDROOTS = "buildroot:"
# Where theirs come from (configs/fragments/hw-*.fragment, userland.fragment).
UPSTREAM = {
    "linux": ["gpl/generated/*/linux/patches", "gpl/generated/*/linux/config", "gpl/generated/*/dts",
              "gpl/board/*/linux", "gpl/patches/linux", "linux", "linux-extra-firmware.mk",
              "board/*/linux.d", "board/*/linux-dev.fragment", "generated/*/linux-firmware.fragment"],
    "uboot": ["gpl/board/*/uboot", "gpl/patches/uboot", "board/*/uboot"],
    "busybox": ["gpl/patches/busybox", "board/common/busybox.fragment"],
    # Its options are ours (WEP), and nothing else says that they changed.
    "wpa_supplicant": ["configs/fragments/userland.fragment"],
}


def files_of(path: Path) -> list:
    if path.is_file():
        return [path]
    return sorted(p for p in path.rglob("*") if p.is_file() and "__pycache__" not in p.parts)


def digest(linux: Path, paths, extra=()) -> str:
    h = hashlib.sha256()
    for f in sorted({f for p in paths for f in files_of(p)}):
        h.update(("%s %s\n" % (f.relative_to(linux).as_posix(), hashlib.sha256(f.read_bytes()).hexdigest())).encode())
    for line in sorted(extra):
        h.update((line + "\n").encode())
    return h.hexdigest()


def tarballs(text: str, archives: dict) -> list:
    """(tarball, path in it) for each build.sh tarball the recipe unpacks; "" is all of it."""
    found = []
    versioned = re.search(r"(?m)^\w+_VERSION = .*\$\(THIMSY_GIT_SHA\)", text)
    for name in archives:
        sha = re.escape(name) + r"-\$\(THIMSY_GIT_SHA\)"
        subs = re.findall(r"(?<![\w-])" + sha + r"/([^\s,)]*)(,?)", text)
        if subs:
            found += [(name, "" if comma else sub) for sub, comma in subs]
        elif re.search(r"(?<![\w-])" + sha, text) or (
                versioned and re.search(r"(?<![\w-])" + re.escape(name) + r"-\$\(\w+_VERSION\)\.tar\.gz", text)):
            found.append((name, ""))
    return sorted(set(found))


def options(linux: Path) -> dict:
    """Package name -> the lines of external.mk with options for it."""
    mk = linux / "external.mk"
    out = {}
    for m in OPTIONS.finditer(mk.read_text(encoding="utf-8") if mk.is_file() else ""):
        out.setdefault(m.group(1).lower().replace("_", "-"), []).append(m.group(0))
    return out


def state(linux: Path, archives: dict, tree_id) -> dict:
    """Package name -> digest of its inputs. tree_id(path) names a repository path's content."""
    out = {}
    more = options(linux)
    for folder in sorted(linux.glob("package/*/")) + sorted(linux.glob("gpl/package/*/")):
        name = folder.name
        if name == "libretro" or not folder.is_dir():   # the cores' shared recipe is no package
            continue
        mk = folder / (name + ".mk")
        text = mk.read_text(encoding="utf-8") if mk.is_file() else ""
        paths = [folder, linux / "gpl/patches" / name] + [linux / p.rstrip("/") for p in OUR_PATH.findall(text)]
        if name.startswith("libretro-"):
            paths.append(linux / "package/libretro")
        extra = more.pop(name, [])
        for tar, sub in tarballs(text, archives):
            src = archives[tar]
            extra.append("%s/%s %s" % (tar, sub, src if src.startswith("sha256:")
                                       else tree_id(src + ("/" + sub if sub else ""))))
        out[name] = ("" if mk.is_file() else BUILDROOTS) + digest(linux, paths, extra)
    for folder in linux.glob("gpl/patches/*/"):
        if folder.is_dir() and folder.name not in out:
            out[folder.name] = BUILDROOTS + digest(linux, [folder], more.pop(folder.name, []))
    for name, lines in more.items():
        out[name] = BUILDROOTS + digest(linux, [], lines)
    for name, globs in UPSTREAM.items():
        out[name] = digest(linux, [p for g in globs for p in linux.glob(g)])
    return out


def changed(old: dict, new: dict) -> list:
    """With nothing known of the tree, nothing. A name only new has counts too: our first patch for a package of
    Buildroot's own, which the tree may have built without it (build.sh skips one that was never built). One
    only old has counts when the recipe is Buildroot's, which builds on without our patches."""
    if not old:
        return []
    return sorted([p for p in new if old.get(p) != new[p]] +
                  [p for p in old if p not in new and old[p].startswith(BUILDROOTS)])


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(prog="tree_changes.py", description=__doc__.split("\n\n")[0])
    ap.add_argument("--linux", type=Path, default=LINUX, help="the linux/ tree (default: this tool's)")
    ap.add_argument("--repo", type=Path, default=LINUX.parent, help="the repository the tarballs come from")
    ap.add_argument("--commit", default="HEAD")
    ap.add_argument("--archives", type=Path, required=True)
    ap.add_argument("--buildroot", default="", help="the Buildroot version")
    ap.add_argument("--old", type=Path, help="what the output tree was last built from; no such file: nothing known")
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args(argv)

    def tree_id(path: str) -> str:
        return subprocess.run(["git", "-C", str(args.repo), "rev-parse", "--verify", "-q",
                               "%s:%s" % (args.commit, path)],
                              stdout=subprocess.PIPE, check=True, universal_newlines=True).stdout.strip()

    try:
        archives = dict(line.split("=", 1) for line in args.archives.read_text(encoding="utf-8").split())
        new = state(args.linux, archives, tree_id)
        old = json.loads(args.old.read_text(encoding="utf-8")) if args.old and args.old.is_file() else {}
        old = old.get("packages", {})
        with open(str(args.out), "w", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps({"buildroot": args.buildroot, "packages": new}, indent=1, sort_keys=True) + "\n")
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        print("tree_changes.py: %s" % e, file=sys.stderr)
        return 2
    for p in changed(old, new):
        print(p)
    return 0


if __name__ == "__main__":
    sys.exit(main())
