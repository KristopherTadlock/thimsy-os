#!/usr/bin/env python3
"""Writes an arcade core's per-game table for the Button Map overlay (arcade_controls_plan.md §7.1).

usage: merge.py CORE SRC_DIR OUT [--lock LOCK] [--cores DIR]
       merge.py crosscheck MAME_TSV FBNEO_TSV [REPORT]
       merge.py terms OUT TABLE...

CORE     mamearcade, mame2003_plus or fbneo
SRC_DIR  what fetch_sources.sh fetched (work/arcade-inputs): mame/, mame2003p/, mamesrc/ (MAME's
         drivers, for the button names), m2003src/ (MAME 2003-Plus's drivers, for where it reads
         each button), and from fbneo/build_fbneo_dump.sh fbneo_dump.txt and fbneo/ (FinalBurn
         Neo's source, for where it reads each button)
OUT      the table (mods/buttonmap-arcade/mame.tsv, mame2003_plus.tsv, fbneo.tsv)
LOCK     mods/retroarch-cores.lock (default: beside this repo's mods/)
DIR      a folder holding the core's locked .so.zip (the build's cache): its hash must be the
         lock's, and the unzipped .so's size and SHA-256 go in the header. Without it the size is
         pins.txt's and #soSha256 is "-".
FBNEO    --fbneo-table: the fbneo.tsv the image ships beside the table (default: OUT's folder), for
         the "names=fbneo:SET" marks of mamearcade and mame2003_plus (regenerate fbneo.tsv first).

Names beyond the cores' own (arcade_controls_plan.md §15.6, the owner's answer A of 2026-12-02):
  - FinalBurn Neo's names for a reviewed Capcom set under libretro MAME and MAME 2003-Plus: the
    line gets only the mark "names=fbneo:SET" in its extras, never FinalBurn Neo's text (it stays
    in fbneo.tsv, under its own licence, and Nano reads it there), and only when MAME names none of
    the set's buttons and FinalBurn Neo reads each button from the same bit of the same input port
    as MAME's button of that number (FBNEO_NAMES_HW, button_order.py); for MAME 2003-Plus also its
    own ports the same as MAME's, and no Capcom punch / kick group (its RetroArch names use "Strong
    Punch" for another button).
  - Thimsy's own names (thimsy_names.tsv) where a core names none of a set's buttons: in the line's
    labels with "names=thimsy" in its extras, in the core's own numbering.

crosscheck compares the MAME names (mame_portnames.py) with FinalBurn Neo's for the sets both tables
have and prints the agreement; with REPORT it also writes every disagreement there. A test output
only: it never ships. terms counts the labels of the tables and writes the vocabulary Nano translates
(ps3xmb/buttonmap/arcade_terms.txt in the patch; every term must be in uiStrings()).

The table: UTF-8, LF, one game per line, sorted by set name (bytes), so Nano finds a line by binary
search and keeps nothing in memory. Lines starting "#" come first ("#" sorts below every set name):
  #core #lockSha256 #soSize #soSha256 #upstream #mame #generator #licence  one value each
  #columns  the game line's columns
  #layout NAME ENTRIES  game button k -> RetroPad id (b a y x l r l2 r2 l3 r3, "-" none), comma-
            separated, then "pad=text" for a pad that does something with no game button number
            (FinalBurn Neo's macros "3x Punch", "AB"; an input such as the Neo Geo's Select)
A game line: set, parent ("-" none), class, players, ways, buttons, layout, labels, extras, tab-
separated; trailing empty fields are left out. buttons is "N" (the highest button index, so 1..N are
the game's buttons) or "~N" (a count: the positions are not known). layout is "on:NAME;off:NAME"
for mamearcade (button profiles on / off), "dev" for mame2003_plus (its device tables, named by
device id) and "c:NAME;m:NAME;6:NAME" for fbneo (Classic 5, Modern 517, 6-Button Panel 261).
labels is game button k's name at k ("|"-separated, "" generic). extras is ";"-separated: "pad=text"
(MAME's pedals on R2 / L2), "l_x=text" ... "r_y=text" (an analog axis: FinalBurn Neo's twin stick
fire on the right stick, a steering wheel), "keyboard" (mahjong and the like), "names=thimsy"
(the labels are Thimsy's own names) or "names=fbneo:SET" (the labels are fbneo.tsv's for SET). A clone whose fields
all equal its parent's line is "set<TAB>=parent".
"""
import argparse
import collections
import hashlib
import io
import os
import re
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import button_order  # noqa: E402
import fbneo_src  # noqa: E402
import mame078_ports  # noqa: E402
import mame2003p  # noqa: E402
import mame_listxml  # noqa: E402
import mame_portnames  # noqa: E402
import mame_profiles  # noqa: E402

GENERATOR = "tools/arcade-inputs/merge.py 4"
COLUMNS = ("set", "parent", "class", "players", "ways", "buttons", "layout", "labels", "extras")
KNOWN_LAYOUTS = {
    "b,a,y,x,l,r": "std", "y,x,l,b,a,r": "sf6", "y,b,x,a,l,r": "neo", "y,x,b,a,l,r": "fourb",
    "y,x,a,b,l,r": "fourc", "y,l,x,b,a,r": "mk",
}
LICENCES = {
    "mamearcade": "GPL-2.0-or-later (parts BSD-3-Clause): derived from MAME 0.289 -listxml, MAME 0.289's driver "
                  "INPUT_PORTS button names and libretro/mame input_retro.cpp; names=thimsy lines: Thimsy's own "
                  "names (Apache-2.0); names=fbneo marks name a set of fbneo.tsv, no FinalBurn Neo text; see NOTICE",
    "mame2003_plus": "MAME 2003-Plus data (the MAME 0.78 licence, non-commercial): button counts from controls.c, "
                     "device tables from mame2003.c, classes from metadata/mame2003-plus.xml; numbers only, "
                     "no names or prose from it (decisions D5, D6); button names from MAME 0.289's drivers "
                     "(GPL-2.0-or-later) by set name; names=thimsy lines: Thimsy's own names (Apache-2.0); "
                     "names=fbneo marks name a set of fbneo.tsv, no FinalBurn Neo text; see NOTICE",
    "fbneo": "FinalBurn Neo licence (non-commercial, no donations; see LICENSE.fbneo.txt beside this file and "
             "NOTICE): derived from FinalBurn Neo's driver input lists and libretro input code; classes and "
             "stick ways from MAME 0.289 -listxml (GPL-2.0-or-later) by set name; names=thimsy lines: "
             "Thimsy's own names (Apache-2.0)",
}
FILES = {"mamearcade": "mame.tsv", "mame2003_plus": "mame2003_plus.tsv", "fbneo": "fbneo.tsv"}
PAD_ORDER = ("b", "a", "y", "x", "l", "r", "l2", "r2", "l3", "r3")
# RetroArch's RETRO_DEVICE_ID_JOYPAD_* (libretro.h) -> the table's names. 2-7 (Select = Coin, Start,
# the d-pad) are the same for every game and stay out.
FB_PAD = {0: "b", 1: "y", 8: "a", 9: "x", 10: "l", 11: "r", 12: "l2", 13: "r2", 14: "l3", 15: "r3"}
FB_DEVICES = (("c", "5"), ("m", "517"), ("6", "261"))
FB_NEOGEO, FB_NEOCD = 0x05010000, 0x05030000
# HARDWARE_SNK_DEDICATED_PCB: the Neo Geo's JAMMA PCB sets (ms5pcb, svcpcb, kf2k3pcb). Neo Geo games,
# but FinalBurn Neo's libretro HW_NEOGEO leaves them out (no macros, Modern the same as Classic).
FB_SNK_PCB = 0x05040000
FB_BOARDROM = 0x08
# FinalBurn Neo's console hardware (burn.h HARDWARE_PREFIX_*): Mega Drive, Game Gear, PC Engine,
# Master System, SG-1000, ColecoVision, MSX, Spectrum, NES, FDS, NGP, Channel F, SNES, Astrocade
# home, GBA, Atari 2600. And the console sets' name prefixes, in case a code moves.
FB_CONSOLES = {0x0c, 0x12, 0x17, 0x18, 0x19, 0x1a, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x24, 0x25, 0x26}
FB_CONSOLE_SETS = re.compile(r"^(md|pce|tg|sgx|sms|gg|sg1k|cv|msx|spec|nes|fds|snes|ngp|chf|gba|a2600|astro)_")
# The vocabulary Nano translates whatever the counts say (arcade_controls_plan.md §7.8).
VOCAB = ("Coin", "Start", "Service", "Test", "Weak Punch", "Medium Punch", "Strong Punch", "Weak Kick",
         "Medium Kick", "Strong Kick", "Jab", "Punch", "Kick", "Jump", "Shot", "Fire", "Bomb", "Attack", "Special",
         "Guard", "Block", "Run", "Accelerate", "Brake", "Gear", "Trigger", "Reload", "Pedal", "Spinner",
         "Trackball", "Steering wheel", "Stick")
# A label becomes a term when this many sets of game classes use it (each line once, =parent clones
# included, summed over the three tables, after CANON). Gambling, mahjong and keypad sets don't count:
# their labels are machine-specific ("Hold 3", "Take Score") and their panels are text tables.
TERM_MIN_COUNT = 15
TERM_SKIP_CLASSES = ("gambling", "mahjong", "keypad")
# Kept as terms whatever the counts say (arcade_controls_plan.md §7.8, build 44): the panel's common
# actions, so a table refresh that moves a count below the line keeps them translated.
VOCAB_MORE = ("High Punch", "Low Punch", "High Kick", "Low Kick", "Turbo", "Thrust", "Hyperspace",
              "Smart Bomb", "Nitro", "Shoot", "Missile", "Cancel", "Throw", "Weak Attack", "Medium Attack",
              "Strong Attack", "Accelerator", "Gear Shift", "Shift Up", "Shift Down", "Gun Trigger", "Collect")

# ---- CANON: fewer names for one action across the tables (reviewed by hand, build 44) ----
#
# Applied to every label and extra text before a table is written. Whole labels only, never a word
# inside one. Contextual groups first: a group is renamed only when all of its names are on the game's
# buttons, because a name alone can mean different buttons ("Strong Punch" is Capcom's medium punch in
# MAME's Jab / Strong / Fierce names, and the heavy punch in Weak / Medium / Strong). The new names are
# Thimsy's own vocabulary (VOCAB, VOCAB_MORE: short generic words); the per-game data stays the core's.
CANON_GROUPS = (
    (("Jab Punch", "Strong Punch", "Fierce Punch"), ("Weak Punch", "Medium Punch", "Strong Punch")),
    (("Short Kick", "Forward Kick", "Roundhouse Kick"), ("Weak Kick", "Medium Kick", "Strong Kick")),
    (("Quick Kick", "Strong Kick", "Fierce Kick"), ("Weak Kick", "Medium Kick", "Strong Kick")),
    # The same names without "Punch" and "Kick" (MAME's tenthdeg).
    (("Jab", "Strong", "Fierce"), ("Weak Punch", "Medium Punch", "Strong Punch")),
    (("Short", "Forward", "Roundhouse"), ("Weak Kick", "Medium Kick", "Strong Kick")),
    # JoJo's Venture / Bizarre Adventure: MAME's Light / Medium / Strong attacks.
    (("Light", "Medium", "Strong"), ("Weak Attack", "Medium Attack", "Strong Attack")),
)
# MAME 2003-Plus keeps Capcom's punch and kick names: RetroArch's Controls menu shows that core's own
# names (controls.c, "B2: Strong Punch" on sf2's medium punch), so with the groups the same word would
# name different buttons in the menu and on the map for the same game under the same core.
CANON_GROUPS_BY_CORE = {"mame2003_plus": CANON_GROUPS[-1:]}
# Whole-label synonyms of buttons, each to a term already translated. The analog pedals' own names
# (extras on r2 / l2: "Accelerate", "Gas Pedal", "Brake Pedal", all translated terms) are kept.
CANON_SAME = {
    "Gas": "Accelerator", "Gas Switch": "Accelerator", "Accel": "Accelerator",
    "Accelerator Button": "Accelerator", "Accelerator Pedal": "Accelerator",
    "Brake Switch": "Brake", "Brake Button": "Brake", "Turbo Button": "Turbo",
    "Shifter": "Gear Shift", "Gear Change": "Gear Shift", "Shift": "Gear Shift", "Shift Gear": "Gear Shift",
}
# Spelling mistakes in the emulators' own names, by word.
CANON_TYPOS = {"Colect": "Collect", "Starrt": "Start"}


def canon_label(label):
    """One label's CANON name (synonyms and spelling, not the contextual groups)."""
    if not label:
        return label
    label = re.sub(r"\b(%s)\b" % "|".join(CANON_TYPOS), lambda m: CANON_TYPOS[m.group(1)], label)
    return CANON_SAME.get(label, label)


def canon_labels(labels, groups=CANON_GROUPS):
    """A game's button names with CANON applied: the groups (all of a group's names present, each
    once), then the synonyms and spelling of every name."""
    out = list(labels)
    for names, to in groups:
        if all(out.count(n) == 1 for n in names):
            for n, t in zip(names, to):
                out[out.index(n)] = t
    return [canon_label(x) for x in out]


def canon_extras(extras):
    """An extras field ("r2=Accel;l2=Brake") with CANON's names for the texts."""
    if not extras:
        return extras
    parts = []
    for e in extras.split(";"):
        key, eq, text = e.partition("=")
        parts.append(key + eq + canon_label(text) if eq else e)
    return ";".join(parts)


def canon_row(row, groups=CANON_GROUPS):
    if row.get("labels"):
        row["labels"] = labels_field(canon_labels(row["labels"].split("|"), groups))
    if row.get("extras"):
        row["extras"] = canon_extras(row["extras"])
    return row


class MergeError(ValueError):
    pass


# ---- names beyond the cores' own (arcade_controls_plan.md §15.6) ----
#
# FinalBurn Neo's names for reviewed Capcom sets: where FinalBurn Neo reads each of player 1's buttons
# and where MAME 0.289 does, tied by a reviewed table of the boards' input ports (FinalBurn Neo's
# CpsInpNNN is the byte at the board's address NNN; MAME's 16-bit ports read the even byte as bits
# 8-15): CPS-1 IN1 at 0x800000 (players 1 and 2), IN2 the CPS-B's extra buttons (kicks); CPS-2 IN0
# at 0x804000 (players 1 and 2), IN1 at 0x804010 (the kicks), IN2 at 0x804020. Keyed by MAME's
# source file. Reviewed 2026-12-02 against MAME 0.289's cps1.cpp / cps2.cpp maps and FinalBurn Neo
# 85c8923's d_cps1.cpp / d_cps2.cpp input lists. The check is per set and by bit, never by name.
FBNEO_NAMES_HW = {
    "capcom/cps1.cpp": ("src/burn/drv/capcom/d_cps1.cpp",
                        {"CpsInp000": ("IN1", 8), "CpsInp001": ("IN1", 0), "CpsInp176": ("IN2", 8),
                         "CpsInp177": ("IN2", 0), "CpsInp1fc": ("IN2", 8), "CpsInp1fd": ("IN2", 0)}),
    "capcom/cps2.cpp": ("src/burn/drv/capcom/d_cps2.cpp",
                        {"CpsInp000": ("IN0", 8), "CpsInp001": ("IN0", 0), "CpsInp010": ("IN1", 8),
                         "CpsInp011": ("IN1", 0), "CpsInp020": ("IN2", 8), "CpsInp021": ("IN2", 0)}),
}
# MAME 2003-Plus's RetroArch names (controls.c) call Capcom's medium punch "Strong Punch": FinalBurn
# Neo's Weak / Medium / Strong names would put that word on another button there (§15.2).
CAPCOM_GROUP = {"Weak Punch", "Medium Punch", "Strong Punch", "Weak Kick", "Medium Kick", "Strong Kick"}
THIMSY_NAMES = os.path.join(HERE, "thimsy_names.tsv")
THIMSY_CHECKS = ("neogeo", "one", "comment", "game")


def read_thimsy_names(path=THIMSY_NAMES):
    """{set: {"buttons": N, "labels": [...], "check": ...}} from thimsy_names.tsv, checked."""
    out = {}
    with open(path, encoding="utf-8") as f:
        for no, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            p = line.split("\t")
            if len(p) != 4 or not re.fullmatch(r"[a-z0-9_]{1,64}", p[0]) or not p[1].isdigit():
                raise MergeError("%s:%d: not set, buttons, names, check" % (path, no))
            n, labels = int(p[1]), p[2].split("|")
            if p[0] in out or len(labels) != n or not any(labels) or p[3] not in THIMSY_CHECKS:
                raise MergeError("%s:%d: %s" % (path, no, line))
            if any(x != safe_text(x) or x != canon_label(x) for x in labels):
                raise MergeError("%s:%d: a name the table can't hold, or not CANON's" % (path, no))
            if p[3] == "one" and n != 1:
                raise MergeError("%s:%d: \"one\" with %d buttons" % (path, no, n))
            out[p[0]] = {"buttons": n, "labels": labels, "check": p[3]}
    return out


def thimsy_terms(path=THIMSY_NAMES):
    return sorted({x for e in read_thimsy_names(path).values() for x in e["labels"] if x})


def add_extra(row, extra):
    row["extras"] = ";".join(x for x in (row.get("extras"), extra) if x)


def has_names(row):
    return any((row.get("labels") or "").split("|")) or "names=" in (row.get("extras") or "")


def thimsy_order(other, pn, convert):
    """order_of for apply_thimsy: (set, parent) -> {the core's button k: MAME's button} or None.

    other: {set: where the core reads player 1's inputs} (fbneo_src, mame078_ports); pn: MAME 0.289's
    (mame_portnames); convert: button_order.from_fbneo or from_masks. A set proves its own order when
    MAME's ports for it are read; a failing proof is final. Only a clone MAME 0.289 has no readable
    ports for (renamed since, or behind a macro the parser does not expand) takes its parent's proof,
    and only when the core reads the clone's inputs exactly as the parent's; a clone the core's
    sources don't have gets nothing."""
    def mame_read(s):
        return s in pn and any(isinstance(k, int) for k in pn[s]["bits"])

    def proof(s):
        m, _ = button_order.order_map(convert(other[s]), button_order.from_masks(pn[s]["bits"]), pn[s]["highest"])
        return m

    def order_of(set_, parent=""):
        if set_ not in other:
            return None
        if mame_read(set_):
            return proof(set_)
        if parent and parent in other and mame_read(parent) and convert(other[set_]) == convert(other[parent]):
            return proof(parent)
        return None
    return order_of


def apply_thimsy(core, rows, names, order_of=None, report=None):
    """Thimsy's names into a core's rows (set or parent in names), where the core names none of the
    set's buttons and has the same known number of them; in the core's numbering: as written for
    mamearcade, for a Neo Geo or one-button game, else order_of(set, parent) ({k: MAME's k} or None;
    thimsy_order decides when a clone may use its parent's proof)."""
    report = report if report is not None else collections.Counter()
    for name in sorted(rows):
        row = rows[name]
        e = names.get(name) or names.get(row.get("parent") or "")
        if not e:
            continue
        b = row.get("buttons") or ""
        if has_names(row):
            report["named by the core"] += 1
            continue
        if b.startswith("~") or not b.isdigit() or int(b) != e["buttons"]:
            report["other button count"] += 1
            continue
        n = e["buttons"]
        if e["check"] == "neogeo" and row.get("class") != "neogeo":
            report["not a Neo Geo game here"] += 1
            continue
        if core == "mamearcade" or n == 1 or e["check"] == "neogeo":
            order = {k: k for k in range(1, n + 1)}
        else:
            order = order_of(name, row.get("parent") or "") if order_of else None
            if order is None:
                report["order not proven"] += 1
                continue
            if any(k != v for k, v in order.items()):
                report["renumbered"] += 1
        row["labels"] = labels_field([e["labels"][order[k] - 1] for k in range(1, n + 1)])
        add_extra(row, "names=thimsy")
        report["applied"] += 1
    for name in sorted(set(names) - set(rows)):
        report["not a set of this core: " + name] += 1
    return report


def fb_table_rows(path):
    """(raw, resolved) rows of a committed fbneo.tsv: {set: fields} as written, and with "=parent"
    followed one step."""
    raw = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            p = line.rstrip("\n").split("\t")
            if not p[0].startswith("#"):
                raw[p[0]] = p[1:]
    _, resolved = read_table(path)
    return raw, resolved


def fbneo_mark(name, buttons, source, fb, pn, extra_check=None, report=None):
    """"fbneo:SET" when FinalBurn Neo's names of the set may label this core's line: a reviewed source
    file, FinalBurn Neo's own names for the set (not Thimsy's), the same known number of buttons,
    and each of FinalBurn Neo's buttons read from the same bit as MAME 0.289's of that number
    (FBNEO_NAMES_HW); extra_check(name, n) may refuse. None else."""
    report = report if report is not None else collections.Counter()
    hw = FBNEO_NAMES_HW.get(source or "")
    if hw is None:
        return None
    raw, resolved = fb["raw"], fb["rows"]
    f = resolved.get(name)
    if f is None:
        report["fbneo: not in fbneo.tsv"] += 1
        return None
    labels = f[6].split("|") if len(f) > 6 and f[6] else []
    extras = f[7].split(";") if len(f) > 7 and f[7] else []
    if not any(labels) or any(e.startswith("names=") for e in extras):
        report["fbneo: no names of its own"] += 1
        return None
    if not buttons.isdigit() or f[4] != buttons or len(labels) != int(buttons):
        report["fbneo: other button count"] += 1
        return None
    n = int(buttons)
    inputs, ports = fb["inputs"].get(name), pn.get(name) if pn else None
    if inputs is None or ports is None:
        report["fbneo: no source to check"] += 1
        return None
    ok, why = button_order.same_order(button_order.from_fbneo(inputs), button_order.from_masks(ports["bits"]),
                                      n, hw[1])
    if not ok:
        report["fbneo: " + why.split(":")[0]] += 1
        return None
    if extra_check is not None:
        why = extra_check(name, n, labels)
        if why:
            report["fbneo: " + why] += 1
            return None
    holder = raw[name][0][1:] if raw.get(name) and raw[name][0].startswith("=") else name
    report["fbneo: marked"] += 1
    return "fbneo:" + holder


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
                if not re.fullmatch(r"[0-9a-f]{64}", parts[1]):
                    raise MergeError("%s gives no SHA-256 for %s: %r" % (lock_path, want, parts[1]))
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
    """{entries string: name} with the known names first, then p1, p2 ... in first-seen order."""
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


def safe_text(text, cap=40):
    """A label as the table can hold it: no field, list or entry separators, spaces collapsed."""
    text = re.sub(r"[\t|;,=\r\n]", " ", text or "")
    return " ".join(text.split())[:cap].strip()


def labels_field(labels):
    labels = [safe_text(x) for x in labels]
    return "|".join(labels) if any(labels) else ""


def mame_rows(listxml, flt_text, input_retro, portnames=None, fbneo=None, report=None):
    """mamearcade's rows. With portnames (mame_portnames.scan), button names and button positions
    for the sets whose ports agree with -listxml, and MAME's pedals as extras. With fbneo ({"raw",
    "rows": fb_table_rows, "inputs": fbneo_src.scan_tree}) and portnames, the "names=fbneo:SET"
    marks (fbneo_mark)."""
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
        row = {"parent": g["parent"], "class": g["class"], "players": str(g["players"]),
               "ways": str(g["ways"]), "buttons": g["buttons"],
               "layout": "on:%s;off:%s" % (names[on], names[off])}
        if portnames is not None and name in portnames:
            apply_portnames(row, portnames[name], pedals=True)
        if fbneo is not None and not has_names(row):
            mark = fbneo_mark(name, row["buttons"], g["source"], fbneo, portnames, report=report)
            if mark:
                add_extra(row, "names=" + mark)
        rows[name] = row
    layouts = sorted((n, ids) for ids, n in names.items())
    version = re.match(r"[0-9.]+", build or "")
    return rows, layouts, version.group(0) if version else "-"


def apply_portnames(row, pn, pedals):
    """Names and positions from MAME's ports, only where they agree with the button count the row
    has (-listxml's highest index or count, or controls.c's highest button): else generic."""
    b = row["buttons"]
    known = not b.startswith("~")
    n = int(b.lstrip("~") or 0)
    if known and pn["highest"] == n and n > 0:
        row["labels"] = labels_field(pn["labels"])
    elif not known and n > 0 and pn["count"] == n:
        row["buttons"] = str(pn["highest"])
        row["labels"] = labels_field(pn["labels"])
    if pedals:
        ex = []
        if "IPT_PEDAL" in pn["pedals"]:
            ex.append("r2=" + (safe_text(pn["pedals"]["IPT_PEDAL"]) or "Accelerate"))
        if "IPT_PEDAL2" in pn["pedals"]:
            ex.append("l2=" + (safe_text(pn["pedals"]["IPT_PEDAL2"]) or "Brake"))
        if ex:
            row["extras"] = ";".join(ex)


# MAME 2003-Plus's ports tied to MAME 0.289's by review, for sets whose order the anchors cannot
# prove (button_order.order_map's units; a set's clones take its entry). Mortal Kombat II (midtunit.c
# at the pinned MAME 2003-Plus, williams/midtunit.cpp at mame0289) reads player 1's Low Punch, Low
# Kick and Block 2 from its third port, which has no joystick, coin or start: its first two ports tie
# by the anchors with no shift, and the third is MAME's IN2 (the same bits for the same buttons, and
# for player 2's). Mortal Kombat 3 (midwunit.c, williams/midwunit.cpp) the same with its second port
# (MAME's IN1: Low Punch, Low Kick and Run) and its coin and start in the fourth (IN2).
M2003_REVIEWED_UNITS = {"mk2": {"#0": ("IN0", 0), "#1": ("IN1", 0), "#2": ("IN2", 0)},
                        "mk3": {"#0": ("IN0", 0), "#1": ("IN1", 0), "#3": ("IN2", 0)}}


def portnames_in_order(pn, order):
    """MAME 0.289's names (mame_portnames) in another core's numbering: order {the core's button k:
    MAME's button} (button_order.order_map). None when the order is not proven."""
    if not order:
        return None
    labels = pn["labels"]
    out = dict(pn)
    out["labels"] = [labels[order[k] - 1] if 0 < order[k] <= len(labels) else "" for k in sorted(order)]
    return out


def mame2003_rows(controls_c, mame2003_c, xml_path, portnames=None, mismatches=None, fbneo=None, m078=None,
                  mame_games=None, report=None):
    """mame2003_plus's rows. Names (D5) come from MAME 0.289's ports by the same set name, only for a
    set whose button count is controls.c's (mismatches gets the others), and with m078
    (mame078_ports.scan) in MAME 2003-Plus's own numbering: where MAME 2003-Plus reads each button
    from the bit of one of MAME 0.289's (thimsy_order, a clone by its parent's proof as for Thimsy's
    names), MAME's names are put on MAME 2003-Plus's button numbers (MAME 0.289 renumbered Mortal
    Kombat's: its 1 is High Punch, MAME 2003-Plus's Low Punch). A set whose order cannot be proven
    (no joystick, coin and start to tie the ports by, a button read from two places ...) still takes
    them by number, as before the check (OWNER_DECISIONS_44.md rr2-4: whether those go generic is the
    owner's call). With fbneo, m078 and mame_games (MAME 0.289's -listxml rows, for the source
    file), the "names=fbneo:SET" marks where MAME 2003-Plus also reads each button where MAME 0.289
    does and FinalBurn Neo's names are no Capcom punch / kick group."""
    tables, games = mame2003p.scan(controls_c, mame2003_c, xml_path)
    report = report if report is not None else collections.Counter()
    order_of = thimsy_order(m078, portnames, button_order.from_masks) if m078 is not None and portnames else None
    rows = {}
    for name, g in games.items():
        buttons = g["buttons"]
        if not g["fromControls"] and g["class"] not in ("stick", "neogeo", "twinstick") and buttons != "0":
            buttons = "~" + buttons
        row = {"parent": g["parent"], "class": g["class"], "players": str(g["players"]),
               "ways": str(g["ways"]), "buttons": buttons, "layout": "dev"}
        if portnames is not None and name in portnames:
            before = row["buttons"]
            pn = portnames[name]
            if order_of is not None and any(pn["labels"]):
                order = order_of(name, g["parent"])
                units = M2003_REVIEWED_UNITS.get(name) or M2003_REVIEWED_UNITS.get(g["parent"])
                if order is None and units and name in m078:
                    order, _ = button_order.order_map(button_order.from_masks(m078[name]),
                                                      button_order.from_masks(pn["bits"]), pn["highest"], units)
                ordered = portnames_in_order(pn, order)
                if ordered is None:
                    report["names: MAME 2003-Plus's order not proven, by number"] += 1
                elif ordered["labels"] != pn["labels"]:
                    report["names: renumbered for MAME 2003-Plus"] += 1
                pn = ordered or pn
            apply_portnames(row, pn, pedals=False)
            if mismatches is not None and not row.get("labels") and any(pn["labels"]):
                mismatches.append((name, before, pn["highest"], pn["count"]))
        if fbneo is not None and m078 is not None and mame_games is not None and not has_names(row):
            def same_ports(set_, n, labels):
                if CAPCOM_GROUP & set(labels):
                    return "a Capcom punch / kick group"
                if set_ not in m078:
                    return "not in MAME 2003-Plus's drivers"
                ok, _ = button_order.same_order(button_order.from_masks(m078[set_]),
                                                button_order.from_masks(portnames[set_]["bits"]), n)
                return "" if ok else "MAME 2003-Plus numbers it differently"
            mg = mame_games.get(name) or {}
            mark = fbneo_mark(name, row["buttons"], mg.get("source"), fbneo, portnames, same_ports, report)
            if mark:
                add_extra(row, "names=" + mark)
        rows[name] = row
    layouts = [(str(dev), ",".join(ids)) for dev, ids in sorted(tables.items())]
    return rows, layouts, "0.78"


# ---- FinalBurn Neo, from fbneo_dump.cpp's output ----

def read_dump(path, report=None):
    """(GIT_VERSION, [driver]) from the harness output. A record the harness does not write, one that is
    there twice and a driver whose records are incomplete are errors; a driver that failed in the harness
    ("X") has no records, and report names it: its game is not in the table."""
    version, drivers, cur = None, [], None
    with open(path, encoding="utf-8", errors="replace") as f:
        for no, line in enumerate(f, 1):
            p = line.rstrip("\n").split("\t")
            kind = p[0]
            try:
                if kind == "V" and version is None:
                    version = p[1]
                elif kind == "S" and cur is None:
                    cur = {"set": p[1], "parent": "" if p[2] == "-" else p[2], "hw": int(p[3], 16),
                           "flags": int(p[4], 16), "players": int(p[5]), "inputs": {}, "macros": {},
                           "desc": collections.defaultdict(list)}
                elif kind == "I" and cur is not None and int(p[1]) not in cur["inputs"]:
                    cur["inputs"][int(p[1])] = (int(p[2]), p[3], "\t".join(p[4:]))
                elif kind == "M" and cur is not None and int(p[1]) not in cur["macros"]:
                    cur["macros"][int(p[1])] = "\t".join(p[2:])
                elif kind == "D" and cur is not None and re.fullmatch(r"-|[IM][0-9]+", p[6]):
                    cur["desc"][p[1]].append((int(p[3]), int(p[4]), int(p[5]), p[6], "\t".join(p[7:])))
                elif kind == "E" and cur is not None and cur["set"] == p[1]:
                    drivers.append(cur)
                    cur = None
                elif kind == "X" and cur is None:
                    if report is not None:
                        report["left out, its driver failed in the dump: " + p[1]] += 1
                else:
                    raise ValueError(kind)
            except (IndexError, ValueError):
                raise MergeError("%s:%d: not what fbneo_dump.cpp writes here: %r" % (path, no, line)) from None
    if version is None or cur is not None:
        raise MergeError("%s is not a complete fbneo_dump.cpp output" % path)
    return version, drivers


def fb_is_console(d):
    return ((d["hw"] >> 24) & 0x7f) in FB_CONSOLES or (d["hw"] & 0x7fff0000) == FB_NEOCD or \
        bool(FB_CONSOLE_SETS.match(d["set"]))


GENERIC_FB = re.compile(r"(?i)^(?:(?:button|fire|btn|shot)\s*(?:\d+|[a-z])|button)$")
FB_NOISE = re.compile(r"(?i)\b(?:start|coin|not in use|unused|unknown|alt\. input|fake|dip)\b|^P[2-9]|^\dP\b")
# A driver's placeholder input ("All Attacks (Fake)", "Not in use 2"): no name for a button.
FB_PLACEHOLDER = re.compile(r"(?i)\b(?:not in use|unused|unknown|fake)\b")


def fb_label(name):
    """An input's name as the panel shows it: "P1 " stripped, "" for a generic numbered name or a
    placeholder (FB_PLACEHOLDER)."""
    name = re.sub(r"^P\d\s+", "", name or "").strip()
    # A placeholder ("All Attacks (Fake)", "Not in use 2") is no name for a button either.
    return "" if GENERIC_FB.match(name) or FB_PLACEHOLDER.search(name) else safe_text(name)


def fb_macro_text(name):
    return safe_text(re.sub(r"^(?:P\d\s+)?(?:Buttons?\s+)?", "", name or ""))


def fb_player1(info, name):
    if re.match(r"^p[2-9]\b", info) or re.match(r"^P[2-9]\b", name):
        return False
    return info.startswith("p1 ") or name.startswith("P1 ") or info.startswith(("mouse ", "mah "))


def fbneo_row(d, mame_games):
    fires = {}
    for idx in sorted(d["inputs"]):
        _, info, name = d["inputs"][idx]
        m = re.fullmatch(r"(?:p1 fire|mouse button) ([1-9][0-9]?)", info)
        if m and fb_player1(info, name) and int(m.group(1)) not in fires:
            fires[int(m.group(1))] = idx
    by_idx = {idx: k for k, idx in fires.items()}
    n = max(fires) if fires else 0
    labels = [fb_label(d["inputs"][fires[k]][2]) if k in fires else "" for k in range(1, n + 1)]
    layouts = {}
    for key, dev in FB_DEVICES:
        ids, macros = ["-"] * n, {}
        for device, _, id_, ref, text in d["desc"].get(dev, []):
            if device != 1 or id_ not in FB_PAD:
                continue
            pad = FB_PAD[id_]
            if ref.startswith("I") and int(ref[1:]) in d["inputs"]:
                idx = int(ref[1:])
                if idx in by_idx:
                    k = by_idx[idx]
                    if ids[k - 1] == "-":
                        ids[k - 1] = pad
                else:
                    # An input with no button number (Neo Geo's Select, Rotate Left ...); a generic
                    # name ("Button B") or a placeholder says nothing, and leaves the pad empty.
                    _, info, name = d["inputs"][idx]
                    if fb_player1(info, name) and not FB_NOISE.search(name):
                        macros.setdefault(pad, fb_label(name))
            elif ref.startswith("M") and int(ref[1:]) in d["macros"]:
                mname = d["macros"][int(ref[1:])]
                if not re.match(r"^P[2-9]\b", mname):
                    macros.setdefault(pad, fb_macro_text(mname))
            elif not FB_NOISE.search(text):
                macros.setdefault(pad, fb_label(text))
        macros = {p: t for p, t in macros.items() if t}
        layouts[key] = ",".join(ids + ["%s=%s" % (p, macros[p]) for p in PAD_ORDER if p in macros])
    extras, keyboard = [], False
    for device, index, id_, ref, text in d["desc"].get("5", []):
        if device == 3:
            keyboard = True
        elif device == 5 and index in (0, 1) and id_ in (0, 1) and "(Fake" not in text:
            key = ("l_" if index == 0 else "r_") + ("x" if id_ == 0 else "y")
            if not any(e.startswith(key + "=") for e in extras) and safe_text(text):
                extras.append("%s=%s" % (key, safe_text(text)))
    extras.sort()
    if keyboard:
        extras.append("keyboard")
    names = " ".join(v[2] for v in d["inputs"].values())
    mg = mame_games.get(d["set"]) or mame_games.get(d["parent"]) or {}
    hw = d["hw"] & 0x7fff0000
    if hw == FB_NEOGEO or (hw == FB_SNK_PCB and mg.get("class") == "neogeo"):
        cls = "neogeo"
    elif keyboard:
        cls = "mahjong"
    elif re.search(r"\bGun\s*[XY]\b|\bLightgun\b", names, re.I):
        cls = "lightgun"
    elif any(e.startswith("r_") for e in extras):
        cls = "twinstick"
    elif mg.get("class") not in (None, "stick", "buttons", "neogeo"):
        cls = mg["class"]
    elif re.search(r"\b(steering|wheel|accelerat)", names, re.I):
        cls = "driving"
    elif re.search(r"\b(dial|paddle|spinner)\b", names, re.I):
        cls = "dial"
    elif re.search(r"\btrack\s*ball\b", names, re.I):
        cls = "trackball"
    elif any(v[1].startswith("p1 up") or v[1].startswith("p1 left") for v in d["inputs"].values()):
        cls = "stick"
    else:
        cls = "buttons"
    return {"parent": d["parent"], "class": cls, "players": str(d["players"]),
            "ways": str(mg["ways"]) if mg.get("ways") else "", "buttons": str(n),
            "layouts": layouts, "labels": labels_field(labels), "extras": ";".join(extras)}


def fbneo_rows(dump_path, mame_games=None, report=None):
    """fbneo's rows from the harness output; mame_games ({set: listxml game}) gives classes and ways."""
    version, drivers = read_dump(dump_path, report)
    # A BIOS's name is never a game, even where another driver shares it (FinalBurn Neo has two
    # "neogeo" drivers); and FinalBurn Neo runs the first driver of a name, so only that one counts.
    bioses = {d["set"] for d in drivers if d["flags"] & FB_BOARDROM}
    first = {}
    for d in drivers:
        first.setdefault(d["set"], d)
    rows, seen = {}, []
    for d in sorted(first.values(), key=lambda d: d["set"].encode()):
        if fb_is_console(d) or d["set"] in bioses:
            continue
        if not re.fullmatch(r"[a-z0-9_]{1,64}", d["set"]):
            if report is not None:
                report["left out, not a set name Nano looks up: " + d["set"]] += 1
            continue
        row = fbneo_row(d, mame_games or {})
        seen.extend(row["layouts"][k] for k, _ in FB_DEVICES)
        rows[d["set"]] = row
    names = layout_names(seen)
    for row in rows.values():
        lay = row.pop("layouts")
        row["layout"] = ";".join("%s:%s" % (k, names[lay[k]]) for k, _ in FB_DEVICES)
    known = set(rows)
    for row in rows.values():
        if row["parent"] and row["parent"] not in known:
            row["parent"] = ""
    layouts = sorted((n, ids) for ids, n in names.items())
    return rows, layouts, version


def fields(row):
    out = [row.get("class", ""), row.get("players", ""), row.get("ways", ""), row.get("buttons", ""),
           row.get("layout", ""), row.get("labels", ""), row.get("extras", "")]
    while out and out[-1] == "":
        out.pop()
    return out


MAX_LINE = 1000        # bytes; Nano's reader takes 1024
MAX_HEADER = 64 << 10  # bytes of all header lines (kMaxHeader)


def check_layouts(layouts):
    """The layouts as Nano's reader takes them, each name once (of two it would keep the last)."""
    names = set()
    for name, ids in layouts:
        entries = ids.split(",")
        if not re.fullmatch(r"[A-Za-z0-9_]{1,32}", name) or name in names or len(entries) > 32:
            raise MergeError("layout %s is there twice, or not one Nano's reader takes" % name)
        names.add(name)
        for e in entries:
            pad, eq, text = e.partition("=")
            if (pad not in PAD_ORDER or not text) if eq else (e not in PAD_ORDER and e not in ("-", "")):
                raise MergeError("layout %s: bad entry %r" % (name, e))
    return names


def check_row(name, row, layouts):
    """Refuses a game line Nano's reader would refuse, or would show wrongly without a word: a name for
    each button or none, and only layouts the table has. The limits are parseGame's
    (NanoButtonMapArcade.cpp)."""
    def number(value, most):
        return re.fullmatch(r"[0-9]{1,4}", value) and int(value) <= most

    b = row.get("buttons", "")
    labels, extras = row.get("labels", ""), row.get("extras", "")
    checks = {
        "parent": not row.get("parent") or re.fullmatch(r"[a-z0-9_]{1,64}", row["parent"]),
        "class": re.fullmatch(r"[a-z]{0,16}", row.get("class", "")),
        "players": not row.get("players") or number(row["players"], 16),
        "ways": not row.get("ways") or number(row["ways"], 16),
        "buttons": not b or number(b[1:] if b[0] == "~" else b, 255),
        # "dev" (mame2003_plus) is the layout named by the device type; type 1 is always there.
        "layout": not row.get("layout") or all((x.partition(":")[2] if ":" in x else "1") in layouts
                                               for x in row["layout"].split(";")),
        "labels": not labels or (b.isdigit() and len(labels.split("|")) == int(b)),
        "extras": not extras or all(re.fullmatch(r"keyboard|names=(thimsy|fbneo:[a-z0-9_]{1,64})|"
                                                 r"([lr]_[xy]|%s)=[^=]+" % "|".join(PAD_ORDER), x)
                                    for x in extras.split(";")),
    }
    for key, ok in checks.items():
        if not ok:
            raise MergeError("%s: bad %s %r (buttons %r)" % (name, key, row.get(key), b))


def render(core, rows, layouts, header):
    """The table's text: header, layouts, then the games sorted by set name with =parent clones. What
    Nano's reader would refuse or misread is refused here, whichever reader it came from."""
    for name in rows:
        if not re.fullmatch(r"[a-z0-9_]{1,64}", name):
            raise MergeError("bad set name %r" % name)
    groups = CANON_GROUPS_BY_CORE.get(core, CANON_GROUPS)
    rows = {name: canon_row(dict(row), groups) for name, row in rows.items()}
    lines = []

    def add(*parts):
        line = "\t".join(parts)
        if any(re.search(r"[\x00-\x1f\x7f]", x) for x in parts):
            raise MergeError("a control character in %r" % line)
        if len(line.encode()) > MAX_LINE:
            raise MergeError("the line of %s is too long for Nano's reader" % " ".join(parts[:2]))
        lines.append(line)

    for key in ("core", "lockSha256", "soSize", "soSha256", "upstream", "mame", "generator", "licence"):
        if not header[key]:
            raise MergeError("no #%s" % key)
        add("#" + key, header[key])
    add("#columns", *COLUMNS)
    names = check_layouts(layouts)
    for name, ids in layouts:
        add("#layout", name, ids)
    if sum(len(x.encode()) + 1 for x in lines) >= MAX_HEADER:
        raise MergeError("the header lines are too long for Nano's reader")
    for name in sorted(rows, key=lambda s: s.encode()):
        row = rows[name]
        check_row(name, row, names)
        parent = row.get("parent") or ""
        mine = fields(row)
        if parent and parent in rows and not rows[parent].get("parent") and fields(rows[parent]) == mine:
            add(name, "=" + parent)
        else:
            add(name, parent or "-", *mine)
    return "\n".join(lines) + "\n"


# ---- reading tables back (crosscheck, terms) ----

def read_table(path):
    """(layouts, {set: fields}) with =parent lines resolved one step."""
    layouts, rows = {}, {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            p = line.rstrip("\n").split("\t")
            if p[0] == "#layout":
                layouts[p[1]] = p[2].split(",")
            elif not p[0].startswith("#"):
                rows[p[0]] = p[1:]
    for name, f in rows.items():
        if f and f[0].startswith("="):
            rows[name] = [f[0][1:]] + rows.get(f[0][1:], ["-"])[1:]
    return layouts, rows


def table_labels(fields_):
    return fields_[6].split("|") if len(fields_) > 6 and fields_[6] else []


STOP = {"button", "p1", "the", "a", "of", "1", "2", "3", "4", "5", "6"}


def words(label):
    return {w for w in re.findall(r"[a-z0-9]+", label.lower()) if w not in STOP}


def crosscheck(mame_tsv, fbneo_tsv):
    """{"sets", "sameCount", "buttons", "agree", "lines"}: the sets with names in both tables, how many
    have the same number of buttons, and the named buttons whose names agree (equal, or a word in
    common: "Jab Punch" and "Weak Punch")."""
    _, mame = read_table(mame_tsv)
    _, fb = read_table(fbneo_tsv)
    out = {"sets": 0, "sameCount": 0, "buttons": 0, "agree": 0, "named": 0, "anywhere": 0, "lines": []}
    same = lambda a, b: a.lower() == b.lower() or bool(words(a) & words(b))  # noqa: E731
    thimsy = lambda f: len(f) > 7 and "names=thimsy" in f[7].split(";")  # noqa: E731
    for name in sorted(set(mame) & set(fb)):
        if thimsy(mame[name]) or thimsy(fb[name]):
            continue   # Thimsy's names on both sides: no check of the parser
        ml, fl = table_labels(mame[name]), table_labels(fb[name])
        if not any(ml) or not any(fl):
            continue
        out["sets"] += 1
        if len(ml) == len(fl):
            out["sameCount"] += 1
        else:
            out["lines"].append("%s\tcount\tMAME %d\tFBNeo %d" % (name, len(ml), len(fl)))
        for k, (a, b) in enumerate(zip(ml, fl), 1):
            if not a or not b:
                continue
            out["buttons"] += 1
            if same(a, b):
                out["agree"] += 1
            else:
                out["lines"].append("%s\tbutton %d\tMAME %s\tFBNeo %s" % (name, k, a, b))
        # The emulators may number a game's buttons differently (FBNeo's Defender: Fire, Smart Bomb,
        # Hyperspace, Thrust; MAME's: Fire, Thrust, Smart Bomb, Hyperspace): a MAME name FBNeo also has
        # for the game, at any position, is still a right name.
        for a in ml:
            if a:
                out["named"] += 1
                out["anywhere"] += any(b and same(a, b) for b in fl)
    return out


def term_counts(paths, skip_classes=()):
    """How often each label, macro and extra text appears in the tables (each game line once), leaving
    out the games of skip_classes."""
    counts = collections.Counter()
    for path in paths:
        layouts, rows = read_table(path)
        lay_count = collections.Counter()
        for f in rows.values():
            if len(f) > 1 and f[1] in skip_classes:
                continue
            for x in set(table_labels(f)):
                if x:
                    counts[x] += 1
            if len(f) > 7:
                for e in f[7].split(";"):
                    if "=" in e and not e.startswith("names="):
                        counts[e.split("=", 1)[1]] += 1
            if len(f) > 5:
                for part in f[5].split(";"):
                    lay_count[part.split(":")[-1]] += 1
        for name, entries in layouts.items():
            for e in entries:
                if "=" in e:
                    counts[e.split("=", 1)[1]] += lay_count.get(name, 0)
    return counts


def is_term(text):
    """A text that may be a term: not printed letters ("AB", "BCD"), a single letter or digit, a
    generic button ("Button 3", "Button X", "Button 3 (rotate)") or a placeholder."""
    return not (re.fullmatch(r"[A-Z0-9]{1,4}", text) or re.fullmatch(r"(?i)\S|button\b.*", text)
                or FB_NOISE.search(text) or " / " in text)


def terms(paths, minimum=TERM_MIN_COUNT, thimsy=THIMSY_NAMES):
    """The labels of game classes used by at least minimum sets, the fixed vocabulary, and every name
    of thimsy_names.tsv. A label with " / " is left out: Nano translates its parts (bmap::translate)."""
    counts = term_counts(paths, TERM_SKIP_CLASSES)
    frequent = {t for t, c in counts.items() if c >= minimum and is_term(t)}
    own = set(thimsy_terms(thimsy)) if thimsy else set()
    return sorted(frequent | set(VOCAB) | set(VOCAB_MORE) | own, key=lambda t: (t.lower(), t))


def write_terms(out, paths):
    lines = ["# The arcade labels Nano translates (arcade_controls_plan.md §7.8): tools/arcade-inputs/merge.py",
             "# terms writes the labels used by %d or more games of game classes in the arcade tables (no gambling," % TERM_MIN_COUNT,
             "# mahjong or keypad sets), a fixed vocabulary, and Thimsy's own names (tools/arcade-inputs/thimsy_names.tsv).",
             "# Each must be in NanoButtonMap.cpp uiStrings() and in every ps3xmb/i18n file (ButtonMapStrings test)."]
    text = "\n".join(lines + terms(paths)) + "\n"
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    return text


def mame_games_for_classes(src):
    path = os.path.join(src, "mame", "mame0289lx.zip")
    if not os.path.isfile(path):
        raise MergeError("%s is missing (fetch_sources.sh)" % path)
    with open(os.path.join(src, "mame", "arcade.flt"), encoding="utf-8") as f:
        games, _ = mame_listxml.scan(path, f.read())
    return games


def fbneo_for_marks(src, fb_table):
    """{"raw", "rows", "inputs"}: the shipped fbneo.tsv and where FinalBurn Neo reads each button
    (fbneo_src.scan_tree over SRC_DIR/fbneo, the harness's clone)."""
    root = os.path.join(src, "fbneo")
    if not os.path.isdir(os.path.join(root, "src", "burn", "drv")):
        raise MergeError("%s is missing (fbneo/build_fbneo_dump.sh clones it)" % root)
    if not os.path.isfile(fb_table):
        raise MergeError("%s is missing (merge.py fbneo first)" % fb_table)
    raw, rows = fb_table_rows(fb_table)
    return {"raw": raw, "rows": rows, "inputs": fbneo_src.scan_tree(root)}


def m078_for(src, report=None):
    root = os.path.join(src, "m2003src")
    if not os.path.isdir(os.path.join(root, "src", "drivers")):
        raise MergeError("%s is missing (fetch_sources.sh)" % root)
    return mame078_ports.scan(root, report=report)


def portnames_for(src, report=None):
    root = os.path.join(src, "mamesrc")
    if not os.path.isdir(os.path.join(root, "src", "mame")):
        raise MergeError("%s is missing (fetch_sources.sh)" % root)
    res = mame_portnames.scan(root, report=report)
    if not res:
        raise MergeError("%s has no driver whose ports can be read (fetch_sources.sh)" % root)
    return res


def main(argv=None):
    argv = sys.argv[1:] if argv is None else list(argv)
    if argv and argv[0] == "crosscheck":
        res = crosscheck(argv[1], argv[2])
        if len(argv) > 3:
            with open(argv[3], "w", encoding="utf-8", newline="\n") as f:
                f.write("\n".join(res["lines"]) + "\n")
        print("sets with names in both: %d; same button count: %d (%.1f%%); buttons named in both: %d, same name "
              "at the same position: %d (%.1f%%); MAME names also in FBNeo's list for the game: %d of %d (%.1f%%)"
              % (res["sets"], res["sameCount"], 100.0 * res["sameCount"] / max(1, res["sets"]), res["buttons"],
                 res["agree"], 100.0 * res["agree"] / max(1, res["buttons"]), res["anywhere"], res["named"],
                 100.0 * res["anywhere"] / max(1, res["named"])))
        return res
    if argv and argv[0] == "terms":
        text = write_terms(argv[1], argv[2:])
        print("%s: %d terms" % (argv[1], len([x for x in text.splitlines() if not x.startswith("#")])))
        return None
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("core", choices=sorted(FILES))
    ap.add_argument("src")
    ap.add_argument("out")
    ap.add_argument("--lock", default=os.path.join(HERE, "..", "..", "mods", "retroarch-cores.lock"))
    ap.add_argument("--cores")
    ap.add_argument("--fbneo-table")
    a = ap.parse_args(argv)
    fb_table = a.fbneo_table or os.path.join(os.path.dirname(os.path.abspath(a.out)), "fbneo.tsv")
    names = read_thimsy_names()
    report = collections.Counter()
    pins = read_pins(os.path.join(HERE, "pins.txt"))[a.core]
    lock = lock_sha(a.lock, a.core)
    size, so_sha = pins["soSize"], "-"
    if a.cores:
        size, so_sha = so_from_zip(a.cores, a.core, lock)
        if size != pins["soSize"]:
            raise MergeError("the locked %s core has %s bytes, pins.txt says %s: is its commit the old one too?"
                             % (a.core, size, pins["soSize"]))
    if a.core == "mamearcade":
        src = os.path.join(a.src, "mame")
        with open(os.path.join(src, "arcade.flt"), encoding="utf-8") as f:
            flt = f.read()
        with open(os.path.join(src, "input_retro.cpp"), encoding="utf-8", errors="replace") as f:
            input_retro = f.read()
        rows, layouts, version = mame_rows(os.path.join(src, "mame0289lx.zip"), flt, input_retro,
                                           portnames_for(a.src, report), fbneo_for_marks(a.src, fb_table), report)
        apply_thimsy(a.core, rows, names, report=report)
    elif a.core == "mame2003_plus":
        src = os.path.join(a.src, "mame2003p")
        with open(os.path.join(src, "controls.c"), encoding="latin-1") as f:
            controls_c = f.read()
        with open(os.path.join(src, "mame2003.c"), encoding="latin-1") as f:
            mame2003_c = f.read()
        mismatches = []
        pn, m078 = portnames_for(a.src, report), m078_for(a.src, report)
        rows, layouts, version = mame2003_rows(controls_c, mame2003_c, os.path.join(src, "mame2003-plus.xml"),
                                               pn, mismatches, fbneo_for_marks(a.src, fb_table), m078,
                                               mame_games_for_classes(a.src), report)
        print("%d sets whose MAME 0.289 button count differs from controls.c: generic names" % len(mismatches))
        apply_thimsy(a.core, rows, names, thimsy_order(m078, pn, button_order.from_masks), report)
    else:
        dump = os.path.join(a.src, "fbneo_dump.txt")
        rows, layouts, git = fbneo_rows(dump, mame_games_for_classes(a.src), report)
        root = os.path.join(a.src, "fbneo")
        if not os.path.isdir(os.path.join(root, "src", "burn", "drv")):
            raise MergeError("%s is missing (fbneo/build_fbneo_dump.sh clones it)" % root)
        inputs, pn = fbneo_src.scan_tree(root), portnames_for(a.src, report)
        apply_thimsy(a.core, rows, names, thimsy_order(inputs, pn, button_order.from_fbneo), report)
        if not re.fullmatch(r"GIT[0-9a-f]{7,40}", git) or not pins["commit"].startswith(git[3:]):
            raise MergeError("the dump is of %s, pins.txt says %s" % (git, pins["commit"]))
        version = "0.289"
    header = {"core": a.core, "lockSha256": lock, "soSize": size, "soSha256": so_sha,
              "upstream": "%s %s" % (pins["repo"], pins["commit"]), "mame": version, "generator": GENERATOR,
              "licence": LICENCES[a.core]}
    text = render(a.core, rows, layouts, header)
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("%s: %d games, %d bytes" % (a.out, len(rows), len(text.encode())))
    for key in sorted(report):
        print("  %s: %d" % (key, report[key]))
    return None


if __name__ == "__main__":
    main()
