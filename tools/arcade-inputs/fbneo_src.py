#!/usr/bin/env python3
"""Where FinalBurn Neo reads player 1's buttons, per set, from its drivers' source (arcade_controls_plan.md
§15.6): a position check, never a name check.

usage: fbneo_src.py FBNEO_SRC FILE [set ...]     prints what it finds (a check by hand)

FBNEO_SRC is libretro/FBNeo at the pinned commit (fbneo/build_fbneo_dump.sh clones it into
work/arcade-inputs/fbneo); FILE a driver source under it (src/burn/drv/capcom/d_cps2.cpp). Nothing
is compiled or run: the C++ is read as text. For every BurnDriver in the file it gives the set name
and, for each "p1 fire k" input of the driver's input list and player 1's joystick, coin and start,
the variable and bit FinalBurn Neo reads ("CpsInp001", 4). button_order.py compares those with the
port bits MAME's driver gives its P1 BUTTONk (mame_portnames.py): through a reviewed table of which
FinalBurn Neo variable is which MAME port byte (merge.py FBNEO_NAMES_HW, Capcom's CPS-1 and CPS-2),
or through the variable that holds player 1's joystick in both. A button whose address is not a
plain variable + bit is not known.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import mame_portnames  # noqa: E402

ENTRY = re.compile(r'\{\s*"([^"]*)"\s*,\s*(\w+)\s*,\s*([^,{}]+?)\s*,\s*"([^"]*)"\s*\}')
ADDR = re.compile(r"^\(?\s*([A-Za-z_]\w*)\s*(?:\+\s*(\d+)|\[\s*(\d+)\s*\])?\s*\)?$")


def strip_comments(text):
    """The C++ without comments, as mame_portnames reads MAME's (strings kept; a "/*" inside a "//"
    comment starts no block comment)."""
    return mame_portnames.strip_comments(text)


def input_lists(text):
    """{list name: [(name, type, address, info)]} of the file's BurnInputInfo arrays."""
    out = {}
    for m in re.finditer(r"\bstruct\s+BurnInputInfo\s+(\w+)\s*\[\s*\]\s*=\s*\{(.*?)\n\s*\}\s*;", text, re.S):
        out[m.group(1)] = [e.groups() for e in ENTRY.finditer(m.group(2))]
    return out


def input_infos(text):
    """{XInputInfo: list name}: STDINPUTINFO(X) reads XInputList, STDINPUTINFOSPEC(X, L) reads L."""
    out = {}
    for m in re.finditer(r"\bSTDINPUTINFO\s*\(\s*(\w+)\s*\)", text):
        out[m.group(1) + "InputInfo"] = m.group(1) + "InputList"
    for m in re.finditer(r"\bSTDINPUTINFOSPEC\s*\(\s*(\w+)\s*,\s*(\w+)\s*\)", text):
        out[m.group(1) + "InputInfo"] = m.group(2)
    return out


def drivers(text):
    """[(set, XInputInfo or None)] in file order."""
    out = []
    for m in re.finditer(r"\bstruct\s+BurnDriver[DX]?\s+\w+\s*=\s*\{(.*?)\}\s*;", text, re.S):
        body = m.group(1)
        name = re.search(r'"([^"]*)"', body)
        info = re.search(r"\b(\w+InputInfo)\b", body)
        if name:
            out.append((name.group(1), info.group(1) if info else None))
    return out


def address(expr):
    """("CpsInp001", 4) for "CpsInp001+4", "CpsInp001 + 4", "CpsInp001[4]" or "CpsInp001"; None else."""
    m = ADDR.match(expr.strip())
    if not m or expr.strip().startswith("&"):
        return None
    return m.group(1), int(m.group(2) or m.group(3) or 0)


P1_WHERE = {"p1 up": "up", "p1 down": "down", "p1 left": "left", "p1 right": "right", "p1 coin": "coin",
            "p1 start": "start"}


def player1_inputs(entries):
    """{k: (variable, bit) or None} for each "p1 fire k" input (the first of each k), and the same
    under "up", "down", "left", "right", "coin", "start" for player 1's joystick, coin and start
    (BIT_DIGITAL inputs only: an analog input is no bit)."""
    out = {}
    for _, kind, addr, info in entries:
        info = info.strip()
        m = re.fullmatch(r"p1 fire (\d+)", info)
        key = int(m.group(1)) if m else P1_WHERE.get(info)
        if key is not None and key not in out:
            out[key] = address(addr) if kind == "BIT_DIGITAL" else None
    return out


def scan(path):
    """{set: player1_inputs} for every driver of the file whose input list is in it."""
    with open(path, encoding="utf-8", errors="replace") as f:
        text = strip_comments(f.read())
    lists, infos = input_lists(text), input_infos(text)
    out = {}
    for name, info in drivers(text):
        entries = lists.get(infos.get(info or "", ""))
        if entries is None or name in out:
            continue
        out[name] = player1_inputs(entries)
    return out


def scan_tree(fbneo_src):
    """scan() over every driver source (src/burn/drv/**/d_*.cpp); the first driver of a set name wins,
    as in FinalBurn Neo."""
    out = {}
    base = os.path.join(fbneo_src, "src", "burn", "drv")
    for dirpath, dirs, files in os.walk(base):
        dirs.sort()
        for fn in sorted(files):
            if fn.startswith("d_") and fn.endswith(".cpp"):
                for name, v in scan(os.path.join(dirpath, fn)).items():
                    out.setdefault(name, v)
    return out


def describe(inputs):
    def addr(v):
        return "%s+%d" % v if v else "?"
    keys = sorted((k for k in inputs if isinstance(k, int))) + [k for k in P1_WHERE.values() if k in inputs]
    return " ".join("%s=%s" % (k, addr(inputs[k])) for k in keys)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) < 2:
        sys.exit(__doc__.split("\n\n")[1])
    res = scan(os.path.join(argv[0], argv[1]))
    for name in sorted(res):
        if len(argv) > 2 and name not in argv[2:]:
            continue
        print("%s\t%s" % (name, describe(res[name])))


if __name__ == "__main__":
    main()
