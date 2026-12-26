#!/usr/bin/env python3
"""Checks that a system image, Android's or Linux's, carries the files Nano's button map reads.

usage: check_buttonmap_assets.py [--arcade] SYSTEM_IMG
       check_buttonmap_assets.py --callouts CONTROLLERS_JSON

Nano reads the pad specs, the RetroPad tables and the browser controls from
/system/etc/nano_xmb/buttonmap, and the controller drawings from /system/etc/nano_xmb/controllers
(controllers.json and the SVGs it names). Without pads.json the RG Cube is taken for a standard pad
and the button map's chord moves to the wrong button; without the rest the map has nothing to draw.

--arcade checks the image the mods made instead (build.sh runs it after them): it must also carry
the arcade cores' per-game tables in /system/etc/nano_xmb/buttonmap/arcade, each table and licence
mods/buttonmap-arcade holds (51-buttonmap-arcade.sh installs them), and controllers.json must name the
arcade panels the tables' classes are drawn on (ARCADE_PANELS; arcade_controls_plan.md 7.4), each SVG
present. Without them every arcade game shows the generic row, or its class's panel falls back to the
table.

SYSTEM_IMG is an ext4 image with the system as root (needs debugfs on PATH), or a folder that becomes the
image's /system/etc: linux/build.sh checks the assets it packs for the Linux image that way.

--callouts checks each drawing's callouts instead (the chips joined to the controls by leader lines,
NanoButtonMapArt's buildDrawing): laid out the way Nano lays them out, at the screen sizes Thimsy meets
(the RG Cube's 720x720, 640x480, 960x544, 1024x768, 1280x720, 1920x1080 and 2560x1440; the chips keep
the panel's own text size), with a chip for each control the way the RG Cube names its keys, with and
without an in-game label after them. No two leader lines may cross, no two chips overlap, no leader run
through a chip, no chip cover a control, no leader run over another control (its circle, a pixel of
line included; with labels only its middle half; a number keypad's key line may pass one other key);
with keys only, no chip be sent off the drawing to the strip under it. Text widths are Roboto's
average, so this is a model of the layout: it fails (exit 1) only on crossing leaders and overlapping
chips, and lists the rest as approximate. The layout test (NanoButtonMapLayout_test's CalloutsReadable,
the real font and code, also with "not mapped" chips and eight hotkeys) is the one that decides.
"""

import glob
import json
import math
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
# What 51-buttonmap-arcade.sh installs of it, by the same patterns (neither takes a hidden file).
ARCADE_FILES = ("*.tsv", "LICENSE.*.txt")
# The arcade panels (every drawing NanoButtonMapArcade.cpp's drawingFor names; the unit test holds the two
# together), in controllers.json with their SVGs.
ARCADE_PANELS = ("arcade1", "arcade2", "arcade3", "arcade4", "arcade6", "neogeo", "twinstick", "dial", "trackball",
                 "lightgun", "driving", "flight")


def arcade_tables(src=ARCADE_SRC):
    """The file names mods/buttonmap-arcade holds (what 51-buttonmap-arcade.sh installs): the tables,
    and the licence texts that must sit beside them (LICENSE.fbneo.txt beside fbneo.tsv, D4)."""
    return sorted(os.path.basename(p) for pattern in ARCADE_FILES
                  for p in glob.glob(os.path.join(glob.escape(src), pattern)))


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


def in_tree(tree, path):
    """Where TREE, a folder laid out as /system/etc, has the image's PATH."""
    return os.path.join(tree, posixpath.relpath(path, "/system/etc"))


def listing(image, folder):
    """{name: size} of the non-empty regular files in FOLDER, None when FOLDER is missing."""
    if os.path.isdir(image):
        try:
            with os.scandir(in_tree(image, folder)) as entries:
                sizes = {e.name: e.stat().st_size for e in entries if e.is_file(follow_symlinks=False)}
        except (FileNotFoundError, NotADirectoryError):
            return None
        return {name: size for name, size in sizes.items() if size}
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


def content(image, path):
    """The text of the image's file PATH."""
    if os.path.isdir(image):
        with open(in_tree(image, path), "rb") as f:
            data = f.read()
    else:
        data = debugfs(image, "cat " + path)
    return data.decode("utf-8", "replace")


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
        catalog = content(image, posixpath.join(CONTROLLERS, CATALOG))
        for path in drawings(catalog)[0]:
            folder = posixpath.dirname(path)
            if folder not in listings:
                listings[folder] = listing(image, folder)
    return missing(listings, catalog, arcade, ARCADE_PANELS if arcade else ())


# ---- callouts (--callouts): a model of NanoButtonMapArt's buildDrawing ----

# The RG Cube's key names for a drawing's controls (what a chip says), else the control's own name.
CHIP_KEYS = {"btn-a": "A", "btn-b": "B", "btn-x": "X", "btn-y": "Y", "btn-l": "L1", "btn-r": "R1", "btn-zl": "L2",
             "btn-zr": "R2", "btn-l1": "L1", "btn-r1": "R1", "btn-l2": "L2", "btn-r2": "R2", "btn-z": "R2",
             "btn-c": "R1", "btn-start": "Start", "btn-select": "Select", "btn-home": "Home", "dpad": "D-pad",
             "stick-l": "Left stick", "stick-r": "Right stick", "btn-l3": "L3", "btn-r3": "R3", "touch": "Touch"}
CHIP_LABEL = "Swap weapon"   # an in-game label (wiibmap53): "B · Swap weapon"
# (width, height, body px): the RG Cube, then the monitors (the chips keep this size even when the
# hotkeys' wrapping shrinks the rest, so the Cube's 20 px body is no other case).
CALLOUT_SIZES = ((720, 720, 24), (640, 480, 16), (960, 544, 18), (1024, 768, 26), (1280, 720, 24),
                 (1920, 1080, 36), (2560, 1440, 40))
EM = 0.5         # Roboto's average advance, in em
LINE = 1.17      # Roboto's ascent + descent, in em
GAP = 3          # px between chips (buildDrawing's gap)
LABEL_CHARS = 14  # NanoButtonMapArt.h kChipLabelChars
LABEL_MIN_CHARS = 4   # kChipLabelMinChars
CAP_STEPS = (0.85, 0.7, 0.55)   # kChipCapSteps: the chips' width capped at these parts of the widest
KEEP_SCALE = 0.75     # kChipLabelKeepScale
OVER_PX = 1.0         # kLeaderOverPx: a line's width
SETTLE_PX = 2         # kSettlePx: how far a chip moves on the whole pixels it is drawn on
# Leaders that may graze a control (its outer half, never its middle): NanoButtonMapLayout_test's kGrazes.
GRAZES = {("dualshock", "btn-square", "btn-cross"), ("n3ds", "btn-y", "stick-r"), ("jaguar", "btn-c", "btn-a"),
          ("jaguar", "btn-c", "btn-b"), ("phone", "btn-fire", "dpad-up"), ("wii", "btn-home", "btn-plus"),
          ("jaguar", "key-2", "btn-pause"), ("keypad", "btn-reset", "btn-2"), ("keypad", "key-1", "btn-3"),
          ("keypad", "key-2", "key-0"), ("keypad", "key-3", "btn-2"), ("keypad", "key-3", "btn-4")}


def text_w(text, px):
    return math.ceil(len(text) * px * EM)   # whole pixels, as measure()


def chip_text(keys, label, px, max_w, cpad):
    """A chip's text: the keys, then " · " and the label, shortened while the chip is wider than
    MAX_W, to 4 characters at least (buildDrawing's labsFor: the longest within the cap)."""
    if not label:
        return keys
    for n in range(LABEL_CHARS, LABEL_MIN_CHARS - 1, -1):
        shown = label if n >= len(label) else label[:n].rstrip() + "…"
        text = keys + " · " + shown
        if text_w(text, px) + 2 * cpad <= max_w:
            break
    return text


class Lab:
    def __init__(self, a, text, cw, ch, prio):
        self.a, self.text, self.cw, self.ch, self.prio = a, text, cw, ch, prio
        self.side = (a.get("side") or "e")[0]
        self.x = self.y = 0.0
        self.at = self.line = None   # leader()'s last answer, and the place and scale it is for
        self.near = (None, ())       # others()'s, and the scale


def prio_of(a):
    """Which chips leave for the strip first (prioOf): system buttons, L3/R3, shoulders, the rest."""
    if a["id"] in ("btn-start", "btn-select", "btn-home", "btn-mode", "btn-back", "btn-plus", "btn-minus", "btn-capture"):
        return 0
    if a["id"] in ("btn-l3", "btn-r3"):
        return 1
    return 2 if a.get("kind") in ("shoulder", "trigger") else 3


def same_control(a, b):
    """Two arrows of one D-pad or stick (sameControl)."""
    return (a.get("kind") == "dpad-dir" and b.get("kind") == "dpad-dir"
            and a["id"].split("-")[0] == b["id"].split("-")[0])


def spread(g, vertical, gap):
    if len(g) < 2:
        return
    k = "y" if vertical else "x"
    size = "ch" if vertical else "cw"
    g.sort(key=lambda l: getattr(l, k))
    before = sum(getattr(l, k) for l in g)
    for i in range(1, len(g)):
        lo = getattr(g[i - 1], k) + getattr(g[i - 1], size) + gap
        if getattr(g[i], k) < lo:
            setattr(g[i], k, lo)
    shift = (before - sum(getattr(l, k) for l in g)) / len(g)
    for l in g:
        setattr(l, k, getattr(l, k) + shift)


def attach(l):
    """Where a chip's leader leaves it (the side facing the control)."""
    return {"w": (l.x + l.cw, l.y + l.ch / 2.0), "e": (l.x, l.y + l.ch / 2.0),
            "n": (l.x + l.cw / 2.0, l.y + l.ch)}.get(l.side, (l.x + l.cw / 2.0, l.y))


def centre(a, vb, s):
    return (a["x"] - vb[0]) * s, (a["y"] - vb[1]) * s


def segs_cross(p, q, r, t):
    """Whether segments pq and rt cross (a shared end does not count)."""
    def apart(a, b, c, d):   # both ends of one on the same side of the other's line, or on it
        dx, dy = b[0] - a[0], b[1] - a[1]
        u = dx * (c[1] - a[1]) - dy * (c[0] - a[0])
        v = dx * (d[1] - a[1]) - dy * (d[0] - a[0])
        return not (u >= 1e-6 and v <= -1e-6 or u <= -1e-6 and v >= 1e-6)
    return not apart(p, q, r, t) and not apart(r, t, p, q)


def uncross(g, vertical, vb, s, gap):
    """Chips on one side trade places while two of their leaders cross (NanoButtonMapArt's uncross)."""
    for _ in range(len(g) * len(g) + 1):
        swapped = False
        for i in range(len(g)):
            for j in range(i + 1, len(g)):
                a, b = g[i], g[j]
                ca, cb = centre(a.a, vb, s), centre(b.a, vb, s)
                if ca == cb or not segs_cross(attach(a), ca, attach(b), cb):
                    continue
                if vertical:
                    a.y, b.y = b.y, a.y
                else:
                    ma, mb = a.x + a.cw / 2.0, b.x + b.cw / 2.0
                    a.x, b.x = mb - a.cw / 2.0, ma - b.cw / 2.0
                swapped = True
        if not swapped:
            return
        spread(g, vertical, gap)


def clamp(g, vertical, lo, hi):
    """A side's chips within the drawing's height (a row within its width), else centred on it."""
    if not g:
        return
    k, size = ("y", "ch") if vertical else ("x", "cw")
    a = min(getattr(l, k) for l in g)
    b = max(getattr(l, k) + getattr(l, size) for l in g)
    shift = 0.0
    if b - a > hi - lo:
        shift = (lo + hi) / 2 - (a + b) / 2
    elif a < lo:
        shift = lo - a
    elif b > hi:
        shift = hi - b
    for l in g:
        setattr(l, k, getattr(l, k) + shift)


def overs_of(l, d, s, middle=False):
    """How many other controls a chip's leader runs over, or only through the MIDDLE half of (oversOf)."""
    return overs_on(l, leader(l, d["viewBox"], s), d, s, (0.0, 0.0), middle)[0]


def others(l, d, s):
    """The controls the leader of L may not run over, as (x, y, r, whether both are keys of a keypad): not a
    touch screen, an arrow of the same D-pad or one that overlaps L's own control."""
    if l.near[0] != s:
        own, vb = l.a, d["viewBox"]
        ax, ay = centre(own, vb, s)
        near = []
        for b in d["anchors"]:
            if b is own or b.get("kind") == "touch" or same_control(own, b):
                continue
            bx, by = centre(b, vb, s)
            br = b.get("r", 0) * s
            if math.hypot(bx - ax, by - ay) >= br + own.get("r", 0) * s:
                near.append((bx, by, br, own.get("kind") == "key" and b.get("kind") == "key"))
        l.near = s, near
    return l.near[1]


def overs_on(l, line, d, s, at, middle):
    """(controls, keys): how many other controls LINE, the leader of L, runs over, the drawing's corner AT, and
    how many of them are keys of a number keypad under a key's line (oversOn)."""
    n = keys = 0
    for bx, by, br, key in others(l, d, s):
        if seg_dist(line[1], line[0], (at[0] + bx, at[1] + by)) < (br * 0.5 if middle else br + OVER_PX):
            n += 1
            keys += key
    return n, keys


def crossings_of(g, vb, s):
    """How many pairs of these leaders cross, as drawn (crossingsOf)."""
    n = 0
    for i in range(len(g)):
        for j in range(i + 1, len(g)):
            if centre(g[i].a, vb, s) != centre(g[j].a, vb, s) and segs_cross(*leader(g[i], vb, s), *leader(g[j], vb, s)):
                n += 1
    return n


def crossings_with(l, everyone, vb, s):
    """How many other leaders a chip's leader crosses."""
    line, own = leader(l, vb, s), centre(l.a, vb, s)
    return sum(o is not l and segs_cross(*line, *leader(o, vb, s)) and centre(o.a, vb, s) != own for o in everyone)


def unobstruct(g, everyone, vertical, d, s, gap):
    """Leaders kept off each other and off the other controls: a column's neighbours trade places when
    that helps, then each chip slides within its room to the fewest crossings, then controls; a row's
    neighbours trade places only to take a leader out of a control's middle (unobstruct)."""
    if not g:
        return
    vb = d["viewBox"]
    k, size = ("y", "ch") if vertical else ("x", "cw")

    def cost(l):
        return crossings_with(l, everyone, vb, s) * 1000 + overs_of(l, d, s)
    g.sort(key=lambda l: getattr(l, k))
    if vertical:
        for i in range(len(g) - 1):
            a, b = g[i], g[i + 1]
            before = cost(a) + cost(b)
            a.y, b.y = b.y, a.y
            if cost(a) + cost(b) < before:
                g[i], g[i + 1] = b, a
            else:
                a.y, b.y = b.y, a.y
    slide(g, cost, k, size, (vb[3] if vertical else vb[2]) * s, gap)
    if vertical:
        return

    def through():
        return sum(overs_of(l, d, s, True) for l in g)

    def total():
        return sum(cost(l) for l in g)
    best = (through(), total())
    for i in range(len(g) - 1):
        if best[0] == 0:
            break
        order, at = list(g), [l.x for l in g]
        a, b = g[i], g[i + 1]
        a.x, b.x = b.x + b.cw - a.cw, a.x
        g[i], g[i + 1] = b, a
        slide(g, cost, k, size, vb[2] * s, gap)
        now = (through(), total())
        if now[0] < best[0] and now[1] < best[1]:
            best = now
            continue
        g[:] = order
        for l, x in zip(g, at):
            l.x = x


def slide(g, cost, k, size, extent, gap):
    """Each chip of G slid within the room its neighbours leave it to where its COST is least."""
    for i, l in enumerate(g):
        cur = getattr(l, k)
        best = cost(l)
        if best == 0:
            continue
        reach = 2 * getattr(l, size)
        lo = getattr(g[i - 1], k) + getattr(g[i - 1], size) + gap if i > 0 else min(cur, 0.0)
        hi = getattr(g[i + 1], k) - gap - getattr(l, size) if i + 1 < len(g) else max(cur, extent - getattr(l, size))
        lo, hi = max(lo, cur - reach), min(hi, cur + reach)
        best_pos = cur
        if lo <= hi:
            for step in range(17):
                p = lo + (hi - lo) * step / 16
                setattr(l, k, p)
                c = cost(l)
                if c < best or (c == best and abs(p - cur) < abs(best_pos - cur)):
                    best, best_pos = c, p
        setattr(l, k, best_pos)


def place(labs, d, s, gap, polish=False):
    vb = d["viewBox"]
    for l in labs:
        lx, ly = l.a.get("label", [l.a["x"], l.a["y"]])
        lx, ly = (lx - vb[0]) * s, (ly - vb[1]) * s
        if l.side == "w":
            l.x, l.y = lx - l.cw, ly - l.ch / 2.0
        elif l.side == "e":
            l.x, l.y = lx, ly - l.ch / 2.0
        elif l.side == "n":
            l.x, l.y = lx - l.cw / 2.0, ly - l.ch
        else:
            l.x, l.y = lx - l.cw / 2.0, ly
    for side in "wens":
        g = [l for l in labs if l.side == side]
        spread(g, side in "we", gap)
        clamp(g, side in "we", 0.0, (vb[3] if side in "we" else vb[2]) * s)
        if side in "we":   # the column's places in the controls' order from the top
            ys = sorted(l.y for l in g)
            g.sort(key=lambda l: (l.a["y"], l.a.get("label", [0, l.a["y"]])[1]))
            for l, y in zip(g, ys):
                l.y = y
        uncross(g, side in "we", vb, s, gap)
    for side in "wens" if polish else "":
        unobstruct([l for l in labs if l.side == side], labs, side in "we", d, s, gap)
    box = [0.0, 0.0, vb[2] * s, vb[3] * s]
    for l in labs:
        box = [min(box[0], l.x), min(box[1], l.y), max(box[2], l.x + l.cw), max(box[3], l.y + l.ch)]
    return box


def drawn_line(l, chip, vb, s, origin):
    """The leader of L with its CHIP where it is drawn, the drawing's unrounded corner at ORIGIN (drawnLine)."""
    there = Lab(l.a, l.text, chip[2], chip[3], l.prio)
    there.x, there.y = chip[0] - origin[0], chip[1] - origin[1]
    return tuple((x + origin[0], y + origin[1]) for x, y in leader(there, vb, s))


def settle(labs, chips, d, s, origin, box, band, gap, labelled):
    """CHIPS, the rects (x, y, w, h) of LABS on whole pixels, with those moved whose line runs over a control
    or which lie on another chip now: at most SETTLE_PX along their side, the chips in the way along with
    them, within BAND, and only where that leaves fewer such chips and no more lines that cross a line or a
    chip (settle). ORIGIN is the drawing's corner before the rounding, BOX the one it is drawn at."""
    vb = d["viewBox"]
    chips = [list(c) for c in chips]

    def line(i):
        return drawn_line(labs[i], chips[i], vb, s, origin)

    def wrong(i):
        n, keys = overs_on(labs[i], line(i), d, s, box, labelled)
        n -= keys > 0   # a number keypad's key line may pass one other key
        return n + sum(j != i and rects_meet(chips[i], chips[j]) for j in range(len(labs)))

    def all_wrong():
        return sum(wrong(i) for i in range(len(labs)))

    def clashes():
        lines = [line(i) for i in range(len(labs))]
        n = 0
        for i in range(len(labs)):
            for j in range(len(labs)):
                n += j != i and seg_hits_rect(*lines[i], chips[j])
                n += (j > i and centre(labs[i].a, vb, s) != centre(labs[j].a, vb, s)
                      and segs_cross(*lines[i], *lines[j]))
        return n
    now = all_wrong()
    if now == 0:
        return chips
    clash = clashes()
    for side in "wens":
        k, size = (1, 3) if side in "we" else (0, 2)
        lo, hi = band[k], band[k] + band[size]
        g = sorted((i for i in range(len(labs)) if labs[i].side == side), key=lambda i: chips[i][k])

        def shove(p, by):
            """Chip P of the side moved, and the ones in its way; False when one would leave the band."""
            chips[g[p]][k] += by
            q = p
            while by > 0 and q + 1 < len(g) and chips[g[q + 1]][k] < chips[g[q]][k] + chips[g[q]][size] + gap:
                chips[g[q + 1]][k] = chips[g[q]][k] + chips[g[q]][size] + gap
                q += 1
            while by < 0 and q > 0 and chips[g[q - 1]][k] > chips[g[q]][k] - gap - chips[g[q - 1]][size]:
                chips[g[q - 1]][k] = chips[g[q]][k] - gap - chips[g[q - 1]][size]
                q -= 1
            return lo <= chips[g[q]][k] and chips[g[q]][k] + chips[g[q]][size] <= hi
        for p in range(len(g)):
            if wrong(g[p]) == 0:
                continue
            was = best = [list(c) for c in chips]
            for step in range(1, SETTLE_PX + 1):
                for by in (-step, step):
                    if shove(p, by):
                        n = all_wrong()
                        if n < now and clashes() <= clash:
                            now, best = n, [list(c) for c in chips]
                    chips = [list(c) for c in was]
            chips = best
    return chips


def rect(l):
    return (math.floor(l.x), math.floor(l.y), l.cw, l.ch)


def rects_meet(a, b):
    return a[0] < b[0] + b[2] and b[0] < a[0] + a[2] and a[1] < b[1] + b[3] and b[1] < a[1] + a[3]


def seg_hits_rect(p, q, r):
    """Liang-Barsky against the rect shrunk by a pixel (segHitsRect)."""
    rx0, ry0, rx1, ry1 = r[0] + 1, r[1] + 1, r[0] + r[2] - 1, r[1] + r[3] - 1
    if rx1 <= rx0 or ry1 <= ry0:
        return False
    t0, t1 = 0.0, 1.0
    dx, dy = q[0] - p[0], q[1] - p[1]
    for pi, qi in ((-dx, p[0] - rx0), (dx, rx1 - p[0]), (-dy, p[1] - ry0), (dy, ry1 - p[1])):
        if pi == 0:
            if qi < 0:
                return False
            continue
        t = qi / pi
        if pi < 0:
            t0 = max(t0, t)
        else:
            t1 = min(t1, t)
        if t0 > t1:
            return False
    return True


def seg_dist(p, q, c):
    dx, dy = q[0] - p[0], q[1] - p[1]
    n = dx * dx + dy * dy
    t = 0.0 if n == 0 else max(0.0, min(1.0, ((c[0] - p[0]) * dx + (c[1] - p[1]) * dy) / n))
    return math.hypot(p[0] + t * dx - c[0], p[1] + t * dy - c[1])


def leader(l, vb, s):
    """The leader as drawn: from the chip to the control's edge. Kept until the chip or the scale changes: the
    layout asks for the same lines over and over."""
    if l.at == (l.x, l.y, s):
        return l.line
    l.at = (l.x, l.y, s)
    sx, sy = attach(l)
    ax, ay = centre(l.a, vb, s)
    d = math.hypot(sx - ax, sy - ay)
    rr = min(l.a.get("r", 0) * s, d)
    l.line = (sx, sy), ((ax + (sx - ax) / d * rr, ay + (sy - ay) / d * rr) if d > 0 else (ax, ay))
    return l.line


def chip_rows(d):
    """The controls a scene shows on drawing D: each anchor, the D-pad's arrows folded into the D-pad."""
    ids = {a["id"] for a in d["anchors"]}
    return [a for a in d["anchors"] if not (a.get("kind") == "dpad-dir" and "dpad" in ids)]


def callout_layout(d, w, h, px, labelled):
    """(labs, stripped, scale, at): the chips buildDrawing would place on drawing D for a WxH screen at body
    size PX, with the in-game label when LABELLED, the controls sent to the strip, and how far from the labs'
    origin the drawing is drawn (it stands on whole pixels, as the chips do)."""
    title = round(px * 1.3)
    small = max(13, round(px * 0.85))
    pad = round(px * 0.75)
    row_h = round(px * 1.55)
    unit = min(w, h)
    if w / h >= 1.70:
        ph = round(h * 0.90)
        pw = min(round(w * 0.80), round(ph * 1.5))
    else:
        margin = max(4, round(unit * 0.02))
        pw, ph = w - 2 * margin, h - 2 * margin
    iw = pw - 2 * pad
    header = max(2, pad // 3) + pad + title * LINE + 2 * small * LINE + pad / 2   # title, emulator, badge
    footer = small * LINE + pad
    view_h = ph - header - footer - pad / 2
    avail_h = view_h - row_h - pad / 2
    if avail_h - 2 * row_h >= view_h * 0.4:   # one hotkey shares the first page
        avail_h -= 2 * row_h
    avail_h = max(avail_h, row_h * 3)
    cpx = max(px, min(40, max(14, round(unit / 30.0))))   # the chips keep the panel's own size (bodyPxFor)
    cpad = max(4, round(cpx * 0.45))
    ch = round(cpx * 1.35)
    rows = [(a, CHIP_KEYS.get(a["id"], a.get("name", a["id"]))) for a in chip_rows(d)]

    def labs_for(cap):
        out = []
        for a, keys in rows:
            text = chip_text(keys, CHIP_LABEL if labelled else "", cpx, cap, cpad)
            out.append(Lab(a, text, text_w(text, cpx) + 2 * cpad, ch, prio_of(a)))
        return out
    fit = fit_chips(labs_for(1e9), d, iw, avail_h)
    if labelled:   # shortened only as far as the drawing needs, the widest chips first
        widest = max([l.cw for l in fit[0] + fit[1]] or [0])
        shortest = fit_chips(labs_for(0), d, iw, avail_h)

        def good(f):
            return len(f[1]) <= len(shortest[1]) and f[2] >= KEEP_SCALE * shortest[2]
        if not good(fit):
            fit = next((f for f in (fit_chips(labs_for(widest * k), d, iw, avail_h) for k in CAP_STEPS) if good(f)),
                       shortest)
    labs, stripped, s, p = fit
    origin = ((iw - (p[2] - p[0])) / 2 - p[0], -p[1])
    box = [math.floor(v + 0.5) for v in origin]
    chips = [(math.floor(origin[0] + l.x + 0.5), math.floor(origin[1] + l.y + 0.5), l.cw, l.ch) for l in labs]
    band = (0, 0, iw, math.ceil(p[3] - p[1]))
    for l, c in zip(labs, settle(labs, chips, d, s, origin, box, band, GAP, labelled)):
        l.x, l.y = c[0] - origin[0], c[1] - origin[1]
    return labs, stripped, s, (box[0] - origin[0], box[1] - origin[1])


def fit_chips(labs, d, iw, avail_h):
    """(labs, stripped, scale, bounds): the largest scale at which drawing D and its chips fit IW x AVAIL_H; a
    chip that collides, or whose leader crosses a chip or another leader, goes to the strip (fitChips)."""
    vb = d["viewBox"]
    stripped = []
    s, bounds = 0.0, [0.0, 0.0, 0.0, 0.0]
    for _ in range(64):
        lo, hi = 0.01, min(iw / vb[2], avail_h / vb[3])
        for _ in range(24):
            mid = (lo + hi) / 2
            b = place(labs, d, mid, GAP)
            if b[2] - b[0] <= iw and b[3] - b[1] <= avail_h:
                lo = mid
            else:
                hi = mid
        s = lo
        bounds = place(labs, d, s, GAP, True)
        worst = None

        def consider(i):
            nonlocal worst
            if worst is None or labs[i].prio < labs[worst].prio:
                worst = i
        for i in range(len(labs)):
            for j in range(i + 1, len(labs)):
                if rects_meet(rect(labs[i]), rect(labs[j])):
                    consider(i if labs[i].prio <= labs[j].prio else j)
        if worst is None:
            for i, l in enumerate(labs):
                p, q = attach(l), centre(l.a, vb, s)
                hit = [j for j in range(len(labs)) if j != i and seg_hits_rect(p, q, rect(labs[j]))]
                if hit:
                    consider(i if l.prio <= labs[hit[0]].prio else hit[0])
                    break
        for i in range(len(labs)):
            for j in range(i + 1, len(labs)):
                if worst is None and crossings_of([labs[i], labs[j]], vb, s):
                    consider(i if labs[i].prio <= labs[j].prio else j)
        if worst is None and labs and s < 0.2 * min(iw / vb[2], avail_h / vb[3]):
            for i in range(len(labs)):
                consider(i)
        if worst is None:
            break
        stripped.append(labs.pop(worst))
    return labs, stripped, s, bounds


def callout_problems(d, w, h, px, labelled):
    """What makes drawing D's callouts hard to read at WxH, body PX (see the module's --callouts)."""
    labs, stripped, s, at = callout_layout(d, w, h, px, labelled)
    return placed_problems(d, labs, stripped, s, labelled, at)


def placed_problems(d, labs, stripped, s, labelled, at=(0.0, 0.0)):
    """The problems of chips LABS placed on drawing D at scale S, its corner AT (STRIPPED: the chips sent to
    the strip)."""
    vb = d["viewBox"]
    # With in-game labels a crowded drawing may send chips to the strip, where the label is whole.
    out = [] if labelled else ["%s leaves the drawing (the strip under it)" % l.a["id"] for l in stripped]
    lines = [leader(l, vb, s) for l in labs]

    def placed(a):
        x, y = centre(a, vb, s)
        return at[0] + x, at[1] + y
    for i, a in enumerate(labs):
        for j in range(i + 1, len(labs)):
            b = labs[j]
            if centre(a.a, vb, s) != centre(b.a, vb, s) and lines_cross(lines[i], lines[j]):
                out.append("the leaders of %s and %s cross" % (a.a["id"], b.a["id"]))
            if rects_meet(rect(a), rect(b)):
                out.append("the chips of %s and %s overlap" % (a.a["id"], b.a["id"]))
    for i, l in enumerate(labs):
        mine = placed(l.a)
        for j, o in enumerate(labs):
            if j != i and seg_hits_rect(lines[i][0], lines[i][1], rect(o)):
                out.append("the leader of %s runs through the chip of %s" % (l.a["id"], o.a["id"]))
        keys_under = 0
        for b in d["anchors"]:   # every control, with a chip or not
            if b["id"] == l.a["id"] or b.get("kind") == "touch" or same_control(l.a, b):
                continue
            c, r = placed(b), b.get("r", 0) * s
            # A control that overlaps it is part of it (the D-pad's arrows, a stick's directions).
            if math.hypot(c[0] - mine[0], c[1] - mine[1]) < r + l.a.get("r", 0) * s:
                continue
            # Its circle and a line's width; with labels the chips are wide, so only its middle half.
            graze = labelled or (d.get("id"), l.a["id"], b["id"]) in GRAZES
            if seg_dist(lines[i][0], lines[i][1], c) < (r * 0.5 if graze else r + OVER_PX):
                # A number keypad's middle keys are reached only over one neighbour.
                keys_under += l.a.get("kind") == "key" and b.get("kind") == "key"
                if not (l.a.get("kind") == "key" and b.get("kind") == "key" and keys_under <= 1):
                    out.append("the leader of %s runs over %s" % (l.a["id"], b["id"]))
            x, y, cw, ch = rect(l)
            nx, ny = min(max(c[0], x), x + cw), min(max(c[1], y), y + ch)
            if math.hypot(nx - c[0], ny - c[1]) < r * 0.75:
                out.append("the chip of %s covers %s" % (l.a["id"], b["id"]))
    return out


def lines_cross(m, n):
    """Whether two leaders cross as the eye sees it: one that ends within half a pixel of the other only
    touches it (the chips stand on whole pixels; the layout test's cross)."""
    return segs_cross(*m, *n) and min(seg_dist(*m, n[0]), seg_dist(*m, n[1]), seg_dist(*n, m[0]), seg_dist(*n, m[1])) >= 0.5


def hard(problem):
    """The problems the model finds as the layout does (crossing leaders, overlapping chips): the rest
    hang on text widths it only guesses."""
    return " cross" in problem or " overlap" in problem


def callouts(catalog_text):
    """Every fixed-label drawing's callout problems at every size, as lines."""
    out = []
    for name, d in sorted(json.loads(catalog_text)["drawings"].items()):
        if d.get("labelMode") == "dynamic" or not d.get("anchors"):
            continue
        d = dict(d, id=name)
        for w, h, px in CALLOUT_SIZES:
            for labelled in (False, True):
                for p in callout_problems(d, w, h, px, labelled):
                    out.append("%s %dx%d %dpx%s: %s" % (name, w, h, px, " labelled" if labelled else "", p))
    return out


def main():
    args = sys.argv[1:]
    if args[:1] == ["--callouts"] and len(args) == 2:
        with open(args[1], encoding="utf-8") as f:
            bad = callouts(f.read())
        soft = [b for b in bad if not hard(b)]
        if soft:
            print("approximate (text widths guessed; NanoButtonMapLayout_test decides):\n  " + "\n  ".join(soft))
        if any(hard(b) for b in bad):
            sys.exit("check_buttonmap_assets: callouts hard to read:\n  " + "\n  ".join(b for b in bad if hard(b)))
        print("no crossing leaders or overlapping chips" if soft else "every drawing's callouts are readable")
        return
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
