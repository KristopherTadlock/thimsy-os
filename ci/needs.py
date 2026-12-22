"""SCRATCH: per package, the ELF files it installed whose needed library is not in its target folder, and run paths into the build folder.

usage: needs.py OUTPUT_DIR PACKAGE...
"""
import os
import re
import subprocess
import sys

out = sys.argv[1]
for pkg in sys.argv[2:]:
    listing = None
    root = os.path.join(out, "per-package", pkg, "target")
    if not os.path.isdir(root):
        print("NOTARGET", pkg)
        continue
    have, elf = set(), []
    own = set()
    builds = [d for d in os.listdir(os.path.join(out, "build")) if d.startswith(pkg + "-") or d == pkg]
    for d in builds:
        f = os.path.join(out, "build", d, ".files-list.txt")
        if os.path.isfile(f):
            for line in open(f, errors="replace"):
                own.add(line.strip().split(",", 1)[-1].lstrip("./"))
    for base, _, files in os.walk(root):
        for n in files:
            p = os.path.join(base, n)
            have.add(n)
            rel = os.path.relpath(p, root)
            if own and rel not in own:
                continue
            if os.path.islink(p) or not os.path.isfile(p):
                continue
            with open(p, "rb") as f:
                if f.read(4) == b"\x7fELF":
                    elf.append((rel, p))
    bad = 0
    for rel, p in sorted(elf):
        d = subprocess.run(["readelf", "-d", p], capture_output=True, text=True).stdout
        missing = [x for x in re.findall(r"\(NEEDED\).*\[(.*)\]", d) if x not in have]
        rpath = [x for x in re.findall(r"\((?:RPATH|RUNPATH)\).*\[(.*)\]", d) if "/build/" in x]
        if missing or rpath:
            bad += 1
            print("BAD", pkg, rel, "missing:", " ".join(missing) or "-", "rpath:", " ".join(rpath) or "-")
    print("CHECKED", pkg, len(elf), "ELF files,", bad, "bad", "" if own else "(no file list: the whole target)")
