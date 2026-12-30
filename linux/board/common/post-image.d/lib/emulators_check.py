#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""Checks that a card's root has the emulators its definitions start.

Usage: emulators_check.py ROOT [--programs FILE]

10-erofs.sh runs it on the assembled root. Nano offers an emulator only when the
program its definition names (/usr/share/thimsy/emulators/<id>.json, launch.linux)
is there. A new version of an emulator that installs its program under another
name, or a mistyped path in a definition, otherwise makes a card without that
emulator, and nothing in the build says so.

Asked for: every definition's programs, each core a definition is for, and for
each system RetroArch's definition gives a default core either that core or
another emulator that is that system's default (Dreamcast's core is not shipped,
Flycast is). A root with no definitions is not checked. FILE is the list of the
programs on the games drive (linux/docs/programs.md 1.3): what an entry's "provides"
names is there too, and must be in one entry only and not in the root as well.

Exit status: 0 everything is there (or nothing to check), 1 something is
missing (every missing part is named), 2 usage. Standard library only.
"""
from __future__ import annotations

import glob
import json
import os
import sys
from typing import FrozenSet, List, Set, Tuple

sys.dont_write_bytecode = True   # no __pycache__ beside the board files
from gpu_check import resolve  # noqa: E402

DEFINITIONS = "usr/share/thimsy/emulators"


def provided(root: str, path: str) -> Tuple[FrozenSet[str], List[str]]:
    """What the list's programs provide, and what is wrong with it."""
    with open(path, encoding="utf-8") as f:
        names = [name for p in json.load(f)["programs"] for name in p["provides"]]
    bad = ["%s (in %d programs of the list)" % (n, names.count(n)) for n in sorted(set(names)) if names.count(n) > 1]
    bad += ["%s (in the list and in the root)" % n for n in sorted(set(names)) if resolve(root, n) is not None]
    return frozenset(names), bad


def runs(root: str, program: str, listed: FrozenSet[str]) -> bool:
    """PROGRAM is in the list, or a file of the root that may be executed (Windows, where the tests run too, has no
    such bit)."""
    if program in listed:
        return True
    full = resolve(root, program)
    return full is not None and (os.name == "nt" or bool(os.stat(full).st_mode & 0o111))


def check(root: str, programs: str = "") -> List[str]:
    listed, bad = provided(root, programs) if programs else (frozenset(), [])
    systems: Set[str] = set()                       # those with a default that is there
    cores: List[Tuple[str, str]] = []               # a default core that is not: its system and file
    for path in sorted(glob.glob(os.path.join(glob.escape(root), DEFINITIONS, "*.json"))):
        name = os.path.basename(path)
        with open(path, encoding="utf-8") as f:
            d = json.load(f)
        there = True
        for program in sorted({e["argv"][0] for e in d.get("launch", {}).get("linux", [])}):
            if not runs(root, program, listed):
                bad.append("%s (%s's program)" % (program, name))
                there = False
        for e in d.get("launch", {}).get("linux", []):
            if "core" in e:
                so = "%s/%s_libretro.so" % (d["cores"]["dir"], e["core"])
                if so not in listed and resolve(root, so) is None:
                    bad.append("%s (%s's core)" % (so, name))
        for e in d.get("defaults", []):
            so = "%s/%s_libretro.so" % (d["cores"]["dir"], e["core"]) if "core" in e else ""
            if so and so not in listed and resolve(root, so) is None:
                cores.append((e["system"], so))
            elif there:
                systems.add(e["system"])
    bad += ["%s (the default core of %s)" % (so, system) for system, so in cores if system not in systems]
    return bad


def main(argv: List[str]) -> int:
    if len(argv) not in (2, 4) or not os.path.isdir(argv[1]) or argv[2:3] not in ([], ["--programs"]):
        print("usage: emulators_check.py ROOT [--programs FILE]", file=sys.stderr)
        return 2
    if not os.path.isdir(os.path.join(argv[1], DEFINITIONS)):
        print("emulators_check: no definitions in the root, nothing to check")
        return 0
    bad = check(argv[1], argv[3] if len(argv) == 4 else "")
    for b in bad:
        print("emulators_check: missing: %s" % b, file=sys.stderr)
    if not bad:
        print("emulators_check: every definition's emulator is there")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
