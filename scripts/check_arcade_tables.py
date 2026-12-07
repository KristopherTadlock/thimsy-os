#!/usr/bin/env python3
"""The drift guard of the Button Map's arcade tables (arcade_controls_plan.md §9).

usage: check_arcade_tables.py LOCK TABLE_DIR [--cores DIR] [--shipped CORE,...] [--kept CORE,...] [--remind OLD_LOCK]

Each table in TABLE_DIR (mods/buttonmap-arcade/*.tsv) names its core (#core) and the core zip it was
made from (#lockSha256, and the unzipped .so's #soSize and #soSha256). A table is stale when the lock
ships another zip for its core: its button positions and names may no longer be the core's. With
--cores (the folder the build unzipped the cores into), the .so the image ships must also have the
header's size (and SHA-256, when the header has one). --shipped limits the check to the cores the
image ships (a core the image does not ship has nothing to drift from). --kept names the cores the
build kept from the base image because the pinned zip could not be downloaded (ALLOW_BUNDLED_CORES=1):
the base's own build, never the lock's, so its size or SHA-256 only warns.

Exits 1 on a stale table, unless ALLOW_STALE=1 is set: then it only warns. With --remind OLD_LOCK it
never fails: it lists the arcade cores whose lock line changed between OLD_LOCK and LOCK, with the
commands that regenerate their tables (scripts/refresh_cores.sh runs it after a refresh), and the
tables made from another core's sources (DEPENDS: the names=fbneo marks, the order of Thimsy's names),
which a header does not record and the build cannot catch.
"""
import hashlib
import os
import sys

REGEN = {
    "mamearcade": "python3 tools/arcade-inputs/merge.py mamearcade work/arcade-inputs mods/buttonmap-arcade/mame.tsv",
    "mame2003_plus": "python3 tools/arcade-inputs/merge.py mame2003_plus work/arcade-inputs "
                     "mods/buttonmap-arcade/mame2003_plus.tsv",
    "fbneo": "tools/arcade-inputs/fbneo/build_fbneo_dump.sh (by hand, never during an AOSP build), then "
             "python3 tools/arcade-inputs/merge.py fbneo work/arcade-inputs mods/buttonmap-arcade/fbneo.tsv",
}

# A table's lines that were proven against another core's sources (arcade_controls_plan.md §15.6):
# {table's core: {core it depends on: why}}. Only the table's own core is in its header, so the
# drift guard can't see these; --remind names them after a refresh.
DEPENDS = {
    "mamearcade": {"fbneo": "its names=fbneo marks were proven against FinalBurn Neo's source and fbneo.tsv"},
    "mame2003_plus": {"fbneo": "its names=fbneo marks were proven against FinalBurn Neo's source and fbneo.tsv",
                      "mamearcade": "its button names and the order of Thimsy's names come from MAME's ports"},
    "fbneo": {"mamearcade": "the order of Thimsy's names and the game classes come from MAME's ports and -listxml"},
}
# Regeneration order: fbneo.tsv first (the MAME tables read it), then the others.
ORDER = {"fbneo": 0, "mamearcade": 1, "mame2003_plus": 2}


def read_lock(path):
    """{core zip name: sha256 or "bundled"}."""
    out = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            parts = line.split()
            if len(parts) >= 2 and not parts[0].startswith("#"):
                out[parts[0]] = parts[1]
    return out


def read_header(path):
    """The table's "#key<TAB>value" header lines (the first value of each)."""
    out = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            if not line.startswith("#"):
                break
            parts = line.rstrip("\n").split("\t")
            if len(parts) >= 2 and parts[0] != "#layout":
                out[parts[0][1:]] = parts[1]
    return out


def tables(folder):
    return sorted(os.path.join(folder, n) for n in os.listdir(folder) if n.endswith(".tsv"))


def problems(lock_path, table_dir, cores_dir=None, shipped=None, kept=None, warnings=None):
    """[message] for every stale table. A kept core's .so (the base's, --kept) that is not the table's
    goes to `warnings` (a list) instead."""
    lock = read_lock(lock_path)
    out = []
    for path in tables(table_dir):
        name = os.path.basename(path)
        h = read_header(path)
        core = h.get("core", "")
        if not core or "lockSha256" not in h:
            out.append("%s: no #core or #lockSha256 header" % name)
            continue
        if shipped is not None and core not in shipped:
            continue
        have = lock.get(core + "_libretro_android.so.zip")
        if have != h["lockSha256"]:
            out.append("%s was made for %s %s, but the lock ships %s" % (name, core, h["lockSha256"], have or "none"))
            continue
        if cores_dir:
            so = os.path.join(cores_dir, core + "_libretro_android.so")
            # Behind Thimsy's MAME names wrapper, should one be installed (tools/arcade-core-wrap, a
            # documented option the image does not ship): the core it loads.
            real = os.path.join(cores_dir, "thimsy-real", core + "_libretro_android.so")
            if os.path.isfile(real):
                so = real
            if not os.path.isfile(so):
                out.append("%s: %s is not in %s" % (name, os.path.basename(so), cores_dir))
                continue
            so_out = out
            if kept and core in kept:
                so_out = warnings if warnings is not None else []
            size = str(os.path.getsize(so))
            if h.get("soSize") != size:
                so_out.append("%s says the .so is %s bytes, the shipped one is %s%s"
                              % (name, h.get("soSize"), size, " (the base's, kept: ALLOW_BUNDLED_CORES)"
                                 if so_out is not out else ""))
            want = h.get("soSha256", "-")
            if want != "-":
                with open(so, "rb") as f:
                    got = hashlib.sha256(f.read()).hexdigest()
                if got != want:
                    so_out.append("%s: the shipped .so's SHA-256 is %s, the table says %s" % (name, got, want))
    return out


def remind(old_lock, new_lock, table_dir):
    """[message] for each arcade core whose lock line changed, and for each table made from a
    changed core's sources (DEPENDS), in regeneration order."""
    old, new = read_lock(old_lock), read_lock(new_lock)

    def changed(core):
        key = core + "_libretro_android.so.zip"
        return old.get(key) != new.get(key)
    found = []
    for path in tables(table_dir):
        core = read_header(path).get("core", "")
        if not core:
            continue
        name, cmd = os.path.basename(path), REGEN.get(core, "tools/arcade-inputs")
        if changed(core):
            found.append((core, "%s changed in the lock: put its commit and .so size in tools/arcade-inputs/pins.txt "
                                "and regenerate %s: %s" % (core, name, cmd)))
            continue
        why = ["%s changed: %s" % (dep, reason) for dep, reason in sorted(DEPENDS.get(core, {}).items())
               if changed(dep)]
        if why:
            found.append((core, "regenerate %s too (%s): %s" % (name, "; ".join(why), cmd)))
    found.sort(key=lambda cm: ORDER.get(cm[0], len(ORDER)))
    out = [msg for _, msg in found]
    if len(out) > 1:
        out.append("in this order: fbneo.tsv first, the MAME tables read it (tools/arcade-inputs/README.md)")
    return out


def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    opts = {}
    for flag in ("--cores", "--shipped", "--kept", "--remind"):
        if flag in args:
            i = args.index(flag)
            opts[flag] = args[i + 1]
            del args[i:i + 2]
    if len(args) != 2:
        sys.exit(__doc__.split("\n\n")[1])
    lock, table_dir = args
    if "--remind" in opts:
        for msg in remind(opts["--remind"], lock, table_dir):
            print("arcade tables: " + msg)
        return 0
    shipped = set(opts["--shipped"].split(",")) if "--shipped" in opts else None
    kept = set(c for c in opts.get("--kept", "").split(",") if c)
    warned = []
    found = problems(lock, table_dir, opts.get("--cores"), shipped, kept, warned)
    for msg in warned:
        print("arcade tables: warning: " + msg, file=sys.stderr)
    for msg in found:
        print("arcade tables: " + msg, file=sys.stderr)
    if not found:
        print("arcade tables match the shipped cores" + (" (but for the kept cores above)" if warned else ""))
        return 0
    if os.environ.get("ALLOW_STALE") == "1":
        print("arcade tables: stale, shipped anyway (ALLOW_STALE=1)", file=sys.stderr)
        return 0
    print("arcade tables: rerun tools/arcade-inputs (README.md), or build with ALLOW_STALE=1", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
