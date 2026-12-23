#!/usr/bin/env python3
# Copyright (C) 2026 The Thimsy OS Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
"""Checks a finished build of Nano for the Android app (docs/android-launcher/02-android-build.md).

  android_build.py check --build build/android --readelf <ndk>/.../llvm-readelf --nm <ndk>/.../llvm-nm
                         [--write]

It fails when
  - the build used a stand-in header, or needed a generated stub, that nano/build/android-build.json does
    not list. Both lists may only shrink: --write drops what is no longer needed, and adds nothing unless
    the file does not exist yet;
  - one of Nano's own files, or libthimsy, calls an Android property function (its settings are its own).
    The compiler's runtime may: it reads the processor's type that way;
  - it needs a library an app may not load, or exports a name.

Fork-only; Python 3.8 or later, standard library only.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from typing import Dict, List, Sequence

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUDGET = os.path.join(ROOT, "nano", "build", "android-build.json")
STAND_IN_DIRS = ("nano/compat/include/", "nano/compat/stubs/include/")
OWN_ARCHIVES = ("libnano_core.a", "libnano_platform_android.a", "libnano_compat.a", "libthimsy/libthimsy.a")
# The NDK's public libraries (its stable list for apps) that Nano links.
ALLOWED_LIBS = {"libEGL.so", "libGLESv2.so", "libGLESv3.so", "libandroid.so", "libbinder_ndk.so", "libc.so", "libdl.so",
                "libjnigraphics.so", "liblog.so", "libm.so", "libmediandk.so", "libnativewindow.so", "libz.so"}


def stand_ins(ninja_deps: str) -> List[str]:
    """The compat headers in the output of `ninja -t deps`, relative to nano/compat/."""
    out = set()
    for line in ninja_deps.splitlines():
        path = os.path.normpath(line.strip()).replace(os.sep, "/")
        for d in STAND_IN_DIRS:
            at = path.find("/" + d)
            if line.startswith(" ") and at >= 0:
                out.add(path[at + 1 + len("nano/compat/"):])
    return sorted(out)


def stubs(generated: str) -> List[str]:
    """The functions test/host/stubgen/gen.py wrote stubs for: each has its name in a comment above it."""
    out = []
    lines = generated.split("\n")
    for i, line in enumerate(lines[:-1]):
        if i and not lines[i - 1] and line.startswith("// ") and lines[i + 1] and not lines[i + 1].startswith("//"):
            out.append(line[3:])
    return sorted(out)


def library(readelf: str) -> Dict[str, List[str]]:
    """{needed, undefined, exported} from `llvm-readelf --dynamic --dyn-syms`."""
    needed = re.findall(r"\(NEEDED\)\s+Shared library: \[([^\]]+)\]", readelf)
    undefined, exported = [], []
    for m in re.finditer(r"^\s*\d+:\s+\S+\s+\S+\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s+([^\s@]+)", readelf, re.M):
        kind, bind, _vis, index, name = m.groups()
        if index == "UND":
            undefined.append(name)
        elif kind != "SECTION" and bind in ("GLOBAL", "WEAK"):
            exported.append(name)
    return {"needed": sorted(needed), "undefined": sorted(undefined), "exported": sorted(exported)}


def property_calls(nm: str) -> List[str]:
    """The Android property functions in `nm -u -A` of Nano's own archives, each with its file."""
    return sorted(ln.strip() for ln in nm.splitlines() if re.search(r"\bU __system_property_\w+$", ln.strip()))


def problems(found: Dict[str, List[str]], budget: Dict[str, List[str]], lib: Dict[str, List[str]],
             properties: Sequence[str] = ()) -> List[str]:
    out = []
    for key, what in (("stand_ins", "stand-in header"), ("stubs", "generated stub")):
        out += ["a new %s: %s" % (what, n) for n in found[key] if n not in budget.get(key, [])]
    out += ["Android's own properties: %s" % n for n in properties]
    out += ["libnano_app.so calls Android's own %s" % n for n in lib["undefined"]
            if "system_property" in n and n != "__system_property_get"]
    out += ["libnano_app.so needs %s, which is not on the list of libraries for apps" % n for n in lib["needed"]
            if n not in ALLOWED_LIBS]
    out += ["libnano_app.so exports %s" % n for n in lib["exported"]]
    return out


def _run(cmd: Sequence[str]) -> str:
    return subprocess.run(cmd, check=True, stdout=subprocess.PIPE, encoding="utf-8", errors="replace").stdout


def main(argv: Sequence[str] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("command", choices=["check"])
    ap.add_argument("--build", required=True)
    ap.add_argument("--readelf", required=True)
    ap.add_argument("--nm", required=True)
    ap.add_argument("--write", action="store_true")
    a = ap.parse_args(argv)
    with open(os.path.join(a.build, "stubgen", "android", "dropped-stubs.cpp"), encoding="utf-8") as f:
        found = {"stand_ins": stand_ins(_run(["ninja", "-C", a.build, "-t", "deps"])), "stubs": stubs(f.read())}
    lib = library(_run([a.readelf, "--wide", "--dynamic", "--dyn-syms", os.path.join(a.build, "libnano_app.so")]))
    calls = property_calls(_run([a.nm, "-u", "-A"] + [os.path.join(a.build, n) for n in OWN_ARCHIVES]))
    budget = {}
    new = not os.path.isfile(BUDGET)
    if not new:
        with open(BUDGET, encoding="utf-8") as f:
            budget = json.load(f)
    print("stand-in headers: %d, generated stubs: %d, libraries: %s"
          % (len(found["stand_ins"]), len(found["stubs"]), " ".join(lib["needed"])))
    if a.write:
        keep = found if new else {k: [n for n in found[k] if n in budget.get(k, [])] for k in found}
        with open(BUDGET, "w", encoding="utf-8", newline="\n") as f:
            json.dump(keep, f, indent=1)
            f.write("\n")
        budget = keep
    bad = problems(found, budget, lib, calls)
    for key in found:
        for n in budget.get(key, []):
            if n not in found[key]:
                bad.append("no longer needed, take it off android-build.json (--write does): %s" % n)
    for b in bad:
        print("android_build: " + b, file=sys.stderr)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
