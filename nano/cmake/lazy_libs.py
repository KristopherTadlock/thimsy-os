#!/usr/bin/env python3
# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""The build's part of nano/platform/linux/lazy: the libraries thimsy-nano loads at their first use.

  lazy_libs.py wraps  <Lazy*.cpp ...> --libs a,b,c
      prints the functions to link with --wrap, one a line, of the libraries named.
  lazy_libs.py header --objdump O --probe P --out H --libs a,b,c
      P is a shared object linked against all of them; writes their sonames, as P needs them, to H.
  lazy_libs.py check  --objdump O --program X --libs a,b,c
      fails when X still needs one of them, so that it would be loaded at the start again.

nano/CMakeLists.txt and nano/platform/linux/tests/mk.d/startup-libs.mk run it; Python 3.8 and nothing else.
"""
import argparse
import re
import subprocess
import sys

LINE = re.compile(r"^NANO_LAZY(?:\d+|_OWN)\((\w+), (\w+)[,)]", re.M)
ANY = re.compile(r"^\s*NANO_LAZY(?:\d+|_OWN)\b", re.M)


def functions(text):
    """(library, function) of every NANO_LAZY line."""
    found = LINE.findall(text)
    if len(found) != len(ANY.findall(text)):
        raise ValueError("a NANO_LAZY line is not of the form NANO_LAZY<n>(library, function, answer)")
    return found


def needed(objdump, path):
    out = subprocess.run([objdump, "-p", path], check=True, stdout=subprocess.PIPE, universal_newlines=True).stdout
    return re.findall(r"^\s*NEEDED\s+(\S+)", out, re.M)


def soname(lib, names):
    """The one of `names` that is library `lib` ("webp" is libwebp.so.7, never libwebpdemux.so.2), or None."""
    for n in names:
        if n.startswith("lib" + lib + ".so"):
            return n
    return None


def main(argv):
    p = argparse.ArgumentParser()
    p.add_argument("command", choices=("wraps", "header", "check"))
    p.add_argument("sources", nargs="*")
    p.add_argument("--libs", required=True)
    p.add_argument("--objdump")
    p.add_argument("--probe")
    p.add_argument("--program")
    p.add_argument("--out")
    a = p.parse_args(argv)
    libs = [n for n in a.libs.split(",") if n]
    if a.command == "wraps":
        for path in a.sources:
            with open(path, encoding="utf-8") as f:
                for lib, fn in functions(f.read()):
                    if lib in libs:
                        print(fn)
        return 0
    if a.command == "header":
        names = needed(a.objdump, a.probe)
        text = "// Written by nano/cmake/lazy_libs.py: the libraries thimsy-nano loads at their first use.\n"
        for lib in libs:
            name = soname(lib, names)
            if name is None:
                print("nano: %s does not need lib%s; it needs: %s" % (a.probe, lib, " ".join(names)), file=sys.stderr)
                return 1
            text += '#define NANO_LAZY_SONAME_%s "%s"\n' % (lib.upper(), name)
        with open(a.out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        return 0
    names = needed(a.objdump, a.program)
    if not names:
        print("nano: %s needs no library at all; is it the program?" % a.program, file=sys.stderr)
        return 1
    bad = [n for n in (soname(lib, names) for lib in libs) if n]
    if bad:
        print("nano: %s loads %s at its start. Some file calls a function of it that has no line in "
              "nano/platform/linux/lazy/Lazy*.cpp; nm -D --undefined-only names the function. Add its line there."
              % (a.program, ", ".join(bad)), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
