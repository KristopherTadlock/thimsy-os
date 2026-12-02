#!/usr/bin/env python3
"""Writes an arcade core's per-game table for the Button Map overlay (arcade_controls_plan.md §7.1).

usage: merge.py CORE SRC_DIR OUT [--lock LOCK] [--cores DIR]

CORE     mamearcade or mame2003_plus (fbneo comes with phase 2's harness)
SRC_DIR  what fetch_sources.sh fetched (work/arcade-inputs)
OUT      the table (mods/buttonmap-arcade/mame.tsv, mame2003_plus.tsv)
LOCK     mods/retroarch-cores.lock (default: beside this repo's mods/)
DIR      a folder holding the core's locked .so.zip (the build's cache): its hash must be the
         lock's, and the unzipped .so's size and SHA-256 go in the header. Without it the size is
         pins.txt's and #soSha256 is "-".

The table: UTF-8, LF, one game per line, sorted by set name (bytes), so Nano finds a line by binary
search and keeps nothing in memory. Lines starting "#" come first ("#" sorts below every set name):
  #core #lockSha256 #soSize #soSha256 #upstream #mame #generator #licence  one value each
  #columns  the game line's columns
  #layout NAME IDS  game button k -> RetroPad id (b a y x l r l2 r2 l3 r3, "-" none), comma-separated
A game line: set, parent ("-" none), class, players, ways, buttons, layout, labels, extras, tab-
separated; trailing empty fields are left out. buttons is "N" (the highest button index, so 1..N are
the game's buttons) or "~N" (a count: the positions are not known). layout is "on:NAME;off:NAME"
for mamearcade (button profiles on / off) and "dev" for mame2003_plus (its device tables, named by
device id). A clone whose fields all equal its parent's line is "set<TAB>=parent".
"""
import argparse
import hashlib
import io
import os
import re
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import mame2003p  # noqa: E402
import mame_listxml  # noqa: E402
import mame_profiles  # noqa: E402

GENERATOR = "tools/arcade-inputs/merge.py 1"
COLUMNS = ("set", "parent", "class", "players", "ways", "buttons", "layout", "labels", "extras")
KNOWN_LAYOUTS = {
    "b,a,y,x,l,r": "std", "y,x,l,b,a,r": "sf6", "y,b,x,a,l,r": "neo", "y,x,b,a,l,r": "fourb",
    "y,x,a,b,l,r": "fourc", "y,l,x,b,a,r": "mk",
}
LICENCES = {
    "mamearcade": "GPL-2.0-or-later (parts BSD-3-Clause): derived from MAME 0.289 -listxml and libretro/mame "
                  "input_retro.cpp; see NOTICE",
    "mame2003_plus": "MAME 2003-Plus data (the MAME 0.78 licence, non-commercial): button counts from controls.c, "
                     "device tables from mame2003.c, classes from metadata/mame2003-plus.xml; numbers only, "
                     "no names or prose (decisions D5, D6); see NOTICE",
}
FILES = {"mamearcade": "mame.tsv", "mame2003_plus": "mame2003_plus.tsv"}


class MergeError(ValueError):
    pass


def read_pins(path):
    pins = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].split()
            if line:
                core, repo, commit, size = line
                pins[core] = {"repo": repo, "commit": commit, "soSize": size}
    return pins


def lock_sha(lock_path, core):
    want = core + "_libretro_android.so.zip"
    with open(lock_path, encoding="utf-8") as f:
        for line in f:
            parts = line.split()
            if len(parts) >= 2 and parts[0] == want:
                return parts[1]
    raise MergeError("%s does not lock %s" % (lock_path, want))


def so_from_zip(cores_dir, core, lock):
    """(size, sha256) of the .so inside the cached core zip, checked against the lock."""
    path = os.path.join(cores_dir, core + "_libretro_android.so.zip")
    with open(path, "rb") as f:
        data = f.read()
    if hashlib.sha256(data).hexdigest() != lock:
        raise MergeError("%s is not the locked file" % path)
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        so = z.read(core + "_libretro_android.so")
    return str(len(so)), hashlib.sha256(so).hexdigest()


def layout_names(layouts):
    """{ids string: name} with the known names first, then p1, p2 ... in first-seen order."""
    names, n = {}, 0
    for ids in layouts:
        if ids in names:
            continue
        key = ",".join(ids.split(",")[:6])
        if key in KNOWN_LAYOUTS and KNOWN_LAYOUTS[key] not in names.values():
            names[ids] = KNOWN_LAYOUTS[key]
        else:
            n += 1
            names[ids] = "p%d" % n
    return names


def mame_rows(listxml, flt_text, input_retro):
    games, build = mame_listxml.scan(listxml, flt_text)
    profiles = mame_profiles.parse(input_retro)
    extra = mame_profiles.FIXED_EXTRA
    off = ",".join(profiles["default"] + extra)
    seen = [off] + [",".join(b["map"] + extra) for b in profiles["branches"]]
    names = layout_names(seen)
    rows = {}
    for name, g in games.items():
        on = ",".join(mame_profiles.profile_for(profiles, name, g["profileParent"],
                                                mame_listxml.source_base(g["source"])) + extra)
        rows[name] = {"parent": g["parent"], "class": g["class"], "players": str(g["players"]),
                      "ways": str(g["ways"]), "buttons": g["buttons"],
                      "layout": "on:%s;off:%s" % (names[on], names[off])}
    layouts = sorted((n, ids) for ids, n in names.items())
    version = re.match(r"[0-9.]+", build or "")
    return rows, layouts, version.group(0) if version else "-"


def mame2003_rows(controls_c, mame2003_c, xml_path):
    tables, games = mame2003p.scan(controls_c, mame2003_c, xml_path)
    rows = {}
    for name, g in games.items():
        buttons = g["buttons"]
        if not g["fromControls"] and g["class"] not in ("stick", "neogeo", "twinstick") and buttons != "0":
            buttons = "~" + buttons
        rows[name] = {"parent": g["parent"], "class": g["class"], "players": str(g["players"]),
                      "ways": str(g["ways"]), "buttons": buttons, "layout": "dev"}
    layouts = [(str(dev), ",".join(ids)) for dev, ids in sorted(tables.items())]
    return rows, layouts, "0.78"


def fields(row):
    out = [row.get("class", ""), row.get("players", ""), row.get("ways", ""), row.get("buttons", ""),
           row.get("layout", ""), row.get("labels", ""), row.get("extras", "")]
    while out and out[-1] == "":
        out.pop()
    return out


def render(core, rows, layouts, header):
    """The table's text: header, layouts, then the games sorted by set name with =parent clones."""
    for name in rows:
        if not re.fullmatch(r"[a-z0-9_]{1,64}", name):
            raise MergeError("bad set name %r" % name)
    lines = []
    for key in ("core", "lockSha256", "soSize", "soSha256", "upstream", "mame", "generator", "licence"):
        value = header[key]
        if not value or "\t" in value or "\n" in value:
            raise MergeError("bad #%s %r" % (key, value))
        lines.append("#%s\t%s" % (key, value))
    lines.append("#columns\t" + "\t".join(COLUMNS))
    for name, ids in layouts:
        lines.append("#layout\t%s\t%s" % (name, ids))
    for name in sorted(rows, key=lambda s: s.encode()):
        row = rows[name]
        parent = row.get("parent") or ""
        mine = fields(row)
        if parent and parent in rows and not rows[parent].get("parent") and fields(rows[parent]) == mine:
            lines.append("%s\t=%s" % (name, parent))
        else:
            lines.append("\t".join([name, parent or "-"] + mine))
    return "\n".join(lines) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("core", choices=sorted(FILES))
    ap.add_argument("src")
    ap.add_argument("out")
    ap.add_argument("--lock", default=os.path.join(HERE, "..", "..", "mods", "retroarch-cores.lock"))
    ap.add_argument("--cores")
    a = ap.parse_args(argv)
    pins = read_pins(os.path.join(HERE, "pins.txt"))[a.core]
    lock = lock_sha(a.lock, a.core)
    size, so_sha = pins["soSize"], "-"
    if a.cores:
        size, so_sha = so_from_zip(a.cores, a.core, lock)
    if a.core == "mamearcade":
        src = os.path.join(a.src, "mame")
        with open(os.path.join(src, "arcade.flt"), encoding="utf-8") as f:
            flt = f.read()
        with open(os.path.join(src, "input_retro.cpp"), encoding="utf-8", errors="replace") as f:
            input_retro = f.read()
        rows, layouts, version = mame_rows(os.path.join(src, "mame0289lx.zip"), flt, input_retro)
    else:
        src = os.path.join(a.src, "mame2003p")
        with open(os.path.join(src, "controls.c"), encoding="latin-1") as f:
            controls_c = f.read()
        with open(os.path.join(src, "mame2003.c"), encoding="latin-1") as f:
            mame2003_c = f.read()
        rows, layouts, version = mame2003_rows(controls_c, mame2003_c, os.path.join(src, "mame2003-plus.xml"))
    header = {"core": a.core, "lockSha256": lock, "soSize": size, "soSha256": so_sha,
              "upstream": "%s %s" % (pins["repo"], pins["commit"]), "mame": version, "generator": GENERATOR,
              "licence": LICENCES[a.core]}
    text = render(a.core, rows, layouts, header)
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("%s: %d games, %d bytes" % (a.out, len(rows), len(text.encode())))


if __name__ == "__main__":
    main()
