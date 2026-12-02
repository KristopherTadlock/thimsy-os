#!/usr/bin/env python3
"""Checks that a system image carries the files Nano's button map reads.

usage: check_buttonmap_assets.py [--arcade] SYSTEM_IMG

Nano reads the pad specs, the RetroPad tables and the browser controls from
/system/etc/nano_xmb/buttonmap, and the controller drawings from /system/etc/nano_xmb/controllers
(controllers.json and the SVGs it names). Without pads.json the RG Cube is taken for a standard pad
and the button map's chord moves to the wrong button; without the rest the map has nothing to draw.

--arcade checks the image the mods made instead (build.sh runs it after them): it must also carry
the arcade cores' per-game tables in /system/etc/nano_xmb/buttonmap/arcade, each table and licence
mods/buttonmap-arcade holds (51-buttonmap-arcade.sh installs them), and controllers.json must name the
arcade panels the tables' classes are drawn on (arcade_controls_plan.md 7.4: arcade1..4, twinstick,
dial, trackball, lightgun, driving, flight), each SVG present. Without them every arcade game shows
the generic row, or its class's panel falls back to the table.

SYSTEM_IMG is an ext4 image with the system as root. Needs debugfs on PATH.
"""

import json
import os
import posixpath
import re
import subprocess
import sys

BUTTONMAP = "/system/etc/nano_xmb/buttonmap"
CONTROLLERS = "/system/etc/nano_xmb/controllers"
BUTTONMAP_FILES = ("pads.json", "retropad.json", "browser.json")
CATALOG = "controllers.json"
ARCADE = BUTTONMAP + "/arcade"
ARCADE_SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "mods", "buttonmap-arcade")
# The arcade panels (NanoButtonMapArcade.cpp drawingFor), in controllers.json with their SVGs.
ARCADE_PANELS = ("arcade1", "arcade2", "arcade3", "arcade4", "arcade6", "neogeo", "twinstick", "dial", "trackball",
                 "lightgun", "driving", "flight")


def arcade_tables(src=ARCADE_SRC):
    """The file names mods/buttonmap-arcade holds (what 51-buttonmap-arcade.sh installs): the tables,
    and the licence texts that must sit beside them (LICENSE.fbneo.txt beside fbneo.tsv, D4)."""
    try:
        return sorted(n for n in os.listdir(src) if n.endswith(".tsv") or re.fullmatch(r"LICENSE\.\w+\.txt", n))
    except OSError:
        return []


def debugfs(image, request):
    """debugfs's output for one request; exits with debugfs's reason when it cannot read the image."""
    proc = subprocess.run(["debugfs", "-R", request, image], capture_output=True)
    if proc.returncode:
        sys.exit("check_buttonmap_assets: debugfs exited %d on %s" % (proc.returncode, image))
    err = proc.stderr.decode("utf-8", "replace")
    why = [line for line in err.splitlines() if line.strip() and not re.match(r"debugfs [0-9]", line)]
    # debugfs exits 0 for a missing file, and for an image it cannot open, and says so on stderr only.
    if why and not any("File not found" in line for line in why):
        sys.exit("check_buttonmap_assets: debugfs could not read %s: %s" % (image, "; ".join(why)))
    return proc.stdout


def listing(image, folder):
    """{name: size} of the non-empty regular files in FOLDER, None when FOLDER is missing."""
    out = debugfs(image, "ls -p " + folder).decode("utf-8", "replace")
    files, seen = {}, False
    for line in out.splitlines():
        # /inode/mode/uid/gid/name/size/
        parts = line.split("/")
        if len(parts) != 8 or parts[0] or parts[7]:
            continue
        seen = True
        mode, name, size = parts[2], parts[5], parts[6]
        if mode.startswith("100") and size.isdigit() and int(size) > 0:
            files[name] = int(size)
    return files if seen else None


def drawings(catalog_text):
    """(paths, problems): the drawings controllers.json names, as absolute paths in the image."""
    try:
        files = [d["file"] for d in json.loads(catalog_text)["drawings"].values()]
    except (ValueError, KeyError, TypeError, AttributeError):
        files = []
    if not files:
        return [], ["%s/%s: no drawings list" % (CONTROLLERS, CATALOG)]
    paths, problems = [], []
    for f in files:
        path = posixpath.normpath(posixpath.join(CONTROLLERS, f)) if isinstance(f, str) else ""
        if path.startswith(CONTROLLERS + "/"):
            paths.append(path)
        else:
            problems.append("%s/%s: drawing %r is outside %s" % (CONTROLLERS, CATALOG, f, CONTROLLERS))
    return sorted(set(paths)), problems


def panels_missing(catalog_text, panels):
    """The PANELS controllers.json does not name, as problems."""
    try:
        names = set(json.loads(catalog_text)["drawings"])
    except (ValueError, KeyError, TypeError):
        names = set()
    return ["%s/%s: no drawing %r (an arcade panel)" % (CONTROLLERS, CATALOG, p) for p in panels if p not in names]


def missing(listings, catalog_text, arcade=(), panels=()):
    """What is missing, given LISTINGS ({folder: listing(), None when missing}), controllers.json's
    text (None when it is missing), the arcade tables the image must carry (ARCADE) and the drawings
    controllers.json must name (ARCADE_PANELS with --arcade)."""
    paths = [posixpath.join(BUTTONMAP, name) for name in BUTTONMAP_FILES]
    paths.append(posixpath.join(CONTROLLERS, CATALOG))
    paths += [posixpath.join(ARCADE, name) for name in arcade]
    problems = []
    if catalog_text is not None:
        more, problems = drawings(catalog_text)
        paths += more
        if panels and not problems:
            problems += panels_missing(catalog_text, panels)
    out = []
    for path in paths:
        folder, name = posixpath.split(path)
        if name not in (listings.get(folder) or {}):
            out.append(path)
    return out + problems


def check(image, arcade=()):
    """What SYSTEM_IMG lacks of the button map's files (and the arcade tables ARCADE), [] when nothing."""
    listings = {BUTTONMAP: listing(image, BUTTONMAP), CONTROLLERS: listing(image, CONTROLLERS)}
    if arcade:
        listings[ARCADE] = listing(image, ARCADE)
    catalog = None
    if CATALOG in (listings[CONTROLLERS] or {}):
        catalog = debugfs(image, "cat " + posixpath.join(CONTROLLERS, CATALOG)).decode("utf-8", "replace")
        for path in drawings(catalog)[0]:
            folder = posixpath.dirname(path)
            if folder not in listings:
                listings[folder] = listing(image, folder)
    return missing(listings, catalog, arcade, ARCADE_PANELS if arcade else ())


def main():
    args = sys.argv[1:]
    arcade = ()
    if args[:1] == ["--arcade"]:
        args = args[1:]
        arcade = arcade_tables()
        if not arcade:
            sys.exit("check_buttonmap_assets: no tables in %s" % os.path.normpath(ARCADE_SRC))
    if len(args) != 1:
        sys.exit(__doc__)
    gone = check(args[0], arcade)
    if gone:
        sys.exit("check_buttonmap_assets: %s lacks the button map's files:\n  %s"
                 % (args[0], "\n  ".join(gone)))
    print("the system image has the button map's files" + (" and the arcade tables" if arcade else ""))


if __name__ == "__main__":
    main()
