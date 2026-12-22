#!/usr/bin/env python3
"""elfscan.py ROOT: every ELF file under ROOT is AArch64, names no build folder in its run path, and
finds each library it needs in ROOT (its own run path, /lib, /usr/lib, or its own bundle's folders)."""
import os, re, subprocess, sys
root = os.path.realpath(sys.argv[1]); bad = []; n = 0; rps = {}
def names(d):
    p = os.path.join(root, d.strip("/"))
    return set(os.listdir(p)) if os.path.isdir(p) else set()
system = names("lib") | names("usr/lib")
bundle = set()
for top, _d, files in os.walk(os.path.join(root, "usr/lib/joey64")): bundle.update(files)
for top, _d, files in os.walk(root):
    for f in files:
        p = os.path.join(top, f)
        if os.path.islink(p) or not os.path.isfile(p): continue
        with open(p, "rb") as h:
            if h.read(4) != b"\x7fELF": continue
        rel = "/" + os.path.relpath(p, root)
        n += 1
        o = subprocess.run(["readelf", "-hd", p], capture_output=True, text=True).stdout
        if "AArch64" not in o: bad.append(rel + " is not AArch64")
        rp = [x for l in re.findall(r"\((?:RUNPATH|RPATH)\).*\[(.*)\]", o) for x in l.split(":") if x]
        for r in rp:
            rps.setdefault(r, []).append(rel)
            if "/build" in r or "per-package" in r or "/home" in r: bad.append("%s has the run path %s" % (rel, r))
        here = set()
        for r in rp: here |= names(r.replace("$ORIGIN", os.path.dirname(rel)))
        if rel.startswith("/usr/lib/joey64/"): here |= bundle
        for so in re.findall(r"\(NEEDED\).*\[(.*)\]", o):
            if so not in system and so not in here: bad.append("%s needs %s, which is not in the root" % (rel, so))
print("elfscan: %d ELF files" % n)
for r, v in sorted(rps.items()): print("  run path %s: %d files, e.g. %s" % (r, len(v), v[0]))
for b in bad: print("FAIL: " + b)
sys.exit(1 if bad or not n else 0)
