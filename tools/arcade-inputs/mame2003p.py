#!/usr/bin/env python3
"""MAME 2003-Plus per-game button counts and its RetroPad device tables (arcade_controls_plan.md
§2.3, decisions D5 and D6).

usage: mame2003p.py CONTROLS_C MAME2003_C MAME2003_PLUS_XML > games.json

- The device tables (game button k -> RetroPad id for RetroPad 1, Fightstick 257, 8-Button 513 and
  6-Button 769) from the EMIT_RETROPAD_* macros in src/mame2003/mame2003.c.
- Per set: players, joystick ways, class and parent from the core's own metadata
  (metadata/mame2003-plus.xml), and the button count as the highest IPT_BUTTONn its controls.c
  labeller answers for. Only the numbers are taken: never a button name, never the
  control_details prose (D5: the names' licence; D6). A set with no labeller of its own takes its
  clone parent's, then its romof (a BIOS such as neogeo); one with none keeps the XML's count.

The labeller for a set is found by name: "<set>_ctrl", or "a<set>_ctrl" for a name C can't start
with ("1942" -> a1942_ctrl). Data only: the C is read as text, never built.
"""
import json
import re
import sys
import xml.etree.ElementTree as ET

RETROPAD = {"B": "b", "A": "a", "Y": "y", "X": "x", "L": "l", "R": "r", "L2": "l2", "R2": "r2",
            "L3": "l3", "R3": "r3"}
# RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, n) = ((n + 1) << 8) | 1
MACROS = {"CLASSIC": None, "FIGHTSTICK": 0, "8BUTTON": 1, "6BUTTON": 2}


class Mame2003Error(ValueError):
    pass


def device_id(sub):
    return 1 if sub is None else ((sub + 1) << 8) | 1


def device_tables(mame2003_c):
    """{device id: [RetroPad id of game button 1, 2, ...]} from the EMIT_RETROPAD_* macros."""
    tables = {}
    for macro, sub in MACROS.items():
        m = re.search(r"#define\s+EMIT_RETROPAD_%s\s*\(\s*DISPLAY_IDX\s*\)(.*?)EMIT_COMMON_CODES" % macro,
                      mame2003_c, re.S)
        if not m:
            raise Mame2003Error("mame2003.c has no EMIT_RETROPAD_%s" % macro)
        buttons = {}
        for pad, k in re.findall(r"OSD_JOYPAD_(\w+)\s*,\s*JOYCODE_##DISPLAY_IDX##_BUTTON(\d+)", m.group(1)):
            if pad not in RETROPAD:
                raise Mame2003Error("unknown RetroPad id OSD_JOYPAD_%s" % pad)
            buttons[int(k)] = RETROPAD[pad]
        if not buttons or sorted(buttons) != list(range(1, len(buttons) + 1)):
            raise Mame2003Error("EMIT_RETROPAD_%s does not cover buttons 1-%d" % (macro, len(buttons)))
        tables[device_id(sub)] = [buttons[k] for k in sorted(buttons)]
    return tables


def button_counts(controls_c):
    """{labeller base name: highest IPT_BUTTONn it labels}, and the labeller each ControlInfo uses."""
    funcs = {}
    for name, body in re.findall(r"const\s+char\s*\*\s*(\w+)_get_ctrl_name\s*\(\s*int\s+type\s*\)\s*\{(.*?)\n\}",
                                 controls_c, re.S):
        idx = [int(n) for n in re.findall(r"case\s+IPT_BUTTON(\d+)\s*:", body)]
        funcs[name] = max(idx) if idx else 0
    counts = {}
    for name, body in re.findall(r"const\s+struct\s+ControlInfo\s+(\w+)_ctrl\s*=\s*\{(.*?)\};", controls_c, re.S):
        m = re.search(r"&\s*(\w+)_get_ctrl_name\s*$", body.strip())
        if m and m.group(1) in funcs:
            counts[name] = funcs[m.group(1)]
        elif "generic_ctrl_label" in body:
            continue
    return counts


def _ways(control):
    m = re.match(r"(?:v)?joy(\d)way", control or "")
    if m:
        return int(m.group(1))
    if control in ("doublejoy8way", "doublejoy4way", "doublejoy2way"):
        return int(control[9])
    return 0


def _class(control, source, buttons):
    c = control or ""
    if "lightgun" in c:
        return "lightgun"
    if "pedal" in c:
        return "driving"
    if c in ("dial", "paddle"):
        return "dial"
    if c == "trackball":
        return "trackball"
    if c.startswith("doublejoy"):
        return "twinstick"
    if c == "stick":
        return "analog"
    if source.rsplit(".", 1)[0] in ("neogeo", "neopcb"):
        return "neogeo"
    if "joy" in c:
        return "stick"
    return "buttons" if buttons else "none"


def scan(controls_c, mame2003_c, xml_path):
    tables = device_tables(mame2003_c)
    counts = button_counts(controls_c)
    games = {}
    for ev, el in ET.iterparse(xml_path):
        if el.tag != "game":
            continue
        name = (el.get("name") or "").lower()
        inp = el.find("input")
        if (not re.fullmatch(r"[a-z0-9_]{1,64}", name) or el.get("runnable") == "no" or inp is None
                or inp.get("coins") in (None, "0")):
            el.clear()
            continue
        source = el.get("sourcefile") or ""
        try:
            xml_buttons = int(inp.get("buttons", "0") or 0)
        except ValueError:
            xml_buttons = 0
        games[name] = {"parent": (el.get("cloneof") or "").lower(), "romof": (el.get("romof") or "").lower(),
                       "players": int(inp.get("players", "1") or 1), "control": inp.get("control", ""),
                       "source": source, "xmlButtons": xml_buttons}
        el.clear()
    out = {}
    for name, g in games.items():
        n = None
        for cand in (name, g["parent"], g["romof"]):
            if not cand:
                continue
            for key in (cand, "a" + cand):
                if key in counts:
                    n = counts[key]
                    break
            if n is not None:
                break
        buttons = n if n is not None else g["xmlButtons"]
        out[name] = {"parent": g["parent"], "players": g["players"], "ways": _ways(g["control"]),
                     "buttons": str(buttons), "class": _class(g["control"], g["source"], buttons),
                     "fromControls": n is not None}
    return tables, out


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    with open(sys.argv[1], encoding="latin-1") as f:
        controls_c = f.read()
    with open(sys.argv[2], encoding="latin-1") as f:
        mame2003_c = f.read()
    tables, games = scan(controls_c, mame2003_c, sys.argv[3])
    json.dump({"devices": {str(k): v for k, v in tables.items()}, "games": games}, sys.stdout, sort_keys=True)
    print()


if __name__ == "__main__":
    main()
