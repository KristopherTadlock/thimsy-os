#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""Checks that a card's root has its GPU driver before the root image is made.

Usage: gpu_check.py ROOT DRIVER

10-erofs.sh runs it on the assembled root (the tier's files with the GPU pack
over them) with card.conf's CARD_GPU_PACK. A tier built without its driver, or
a pack that lost a file, otherwise makes a card that starts to a black screen,
or one where Vulkan programs find no driver, and nothing in the build says so
(DECISIONS.md CU-GPU-LINUX-3).

For panfrost: Mesa's Gallium library with the Panfrost driver in it, EGL, GLES
2 and up, GBM with its backend, PanVK, an ICD file whose library is in the
root, and the Vulkan loader. A driver this table does not name is not checked.

Exit status: 0 everything is there (or nothing to check), 1 something is
missing (every missing part is named), 2 usage. Standard library only.
"""
from __future__ import annotations

import glob
import json
import os
import sys
from typing import List, Optional

# What the message says, and the file under the root.
PANFROST_FILES = (
    ("EGL", "usr/lib/libEGL.so.1"),
    ("OpenGL ES", "usr/lib/libGLESv2.so.2"),
    ("GBM", "usr/lib/libgbm.so.1"),
    ("GBM's backend", "usr/lib/gbm/dri_gbm.so"),
    ("PanVK", "usr/lib/libvulkan_panfrost.so"),
    ("the Vulkan loader", "usr/lib/libvulkan.so.1"),
)
GALLIUM = "usr/lib/libgallium*.so"
# Only Panfrost's own driver reads this variable; a Mesa built without the driver still has the
# name "panfrost" in its table of drivers.
GALLIUM_MARK = b"PAN_MESA_DEBUG"
ICD = "usr/share/vulkan/icd.d/panfrost_icd*.json"


def resolve(root: str, path: str) -> Optional[str]:
    """The file PATH (absolute, or relative to the root) names inside ROOT, following symlinks as
    the running card would; None when there is no such non-empty file."""
    parts = [p for p in path.split("/") if p]
    done: List[str] = []
    hops = 0
    while parts:
        p = parts.pop(0)
        if p == ".":
            continue
        if p == "..":
            del done[-1:]
            continue
        here = os.path.join(root, *done, p)
        if os.path.islink(here):
            hops += 1
            if hops > 40:
                return None
            to = os.readlink(here).replace("\\", "/")
            if to.startswith("/"):
                done = []
            parts = [q for q in to.split("/") if q] + parts
            continue
        done.append(p)
    full = os.path.join(root, *done)
    return full if os.path.isfile(full) and os.path.getsize(full) > 0 else None


def icd_problem(root: str, path: str) -> Optional[str]:
    """Why the ICD file is of no use, or None. The loader takes a library_path with a slash as a
    file (relative to the ICD's folder when it does not start with one) and a bare name as
    dlopen() does."""
    name = "/" + os.path.relpath(path, root).replace(os.sep, "/")
    try:
        with open(path, encoding="utf-8") as f:
            lib = json.load(f)["ICD"]["library_path"]
    except (OSError, ValueError, KeyError, TypeError) as e:
        return "%s is not an ICD file (%s: %s)" % (name, type(e).__name__, e)
    if not isinstance(lib, str) or not lib:
        return "%s names no library_path" % name
    if lib.startswith("/"):
        where = lib
    elif "/" in lib:
        where = os.path.dirname(name) + "/" + lib
    else:
        where = "/usr/lib/" + lib
    if resolve(root, where) is None:
        return "%s names %s, which is not in the root" % (name, lib)
    return None


def check_panfrost(root: str) -> List[str]:
    bad = []
    gallium = [p for p in sorted(glob.glob(os.path.join(glob.escape(root), GALLIUM))) if os.path.isfile(p)]
    if not gallium:
        bad.append("Mesa's Gallium library (/%s)" % GALLIUM)
    else:
        for p in gallium:
            with open(p, "rb") as f:
                if GALLIUM_MARK in f.read():
                    break
        else:
            bad.append("the Panfrost driver in /usr/lib/%s" % os.path.basename(gallium[0]))
    for what, path in PANFROST_FILES:
        if resolve(root, path) is None:
            bad.append("%s (/%s)" % (what, path))
    icds = sorted(glob.glob(os.path.join(glob.escape(root), ICD)))
    if not icds:
        bad.append("PanVK's ICD file (/%s)" % ICD)
    else:
        problems = [icd_problem(root, p) for p in icds]
        if None not in problems:
            bad.extend(p for p in problems if p)
    return bad


CHECKS = {"panfrost": check_panfrost}


def main(argv: List[str]) -> int:
    if len(argv) != 3 or not os.path.isdir(argv[1]):
        print("usage: gpu_check.py ROOT DRIVER", file=sys.stderr)
        return 2
    check = CHECKS.get(argv[2])
    if check is None:
        print("gpu_check: nothing to check for the %s driver" % argv[2])
        return 0
    bad = check(argv[1])
    for b in bad:
        print("gpu_check: missing: %s" % b, file=sys.stderr)
    if not bad:
        print("gpu_check: the %s driver set is complete" % argv[2])
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
