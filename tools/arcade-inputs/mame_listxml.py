#!/usr/bin/env python3
"""Per-game panel classes from MAME's -listxml, for the arcade machines the libretro MAME core
(mamearcade) is built with (arcade_controls_plan.md §5.2, §9).

usage: mame_listxml.py LISTXML(.zip|.xml) ARCADE_FLT > games.json

Kept: machines whose source file is in arcade.flt (the mamearcade subtarget's driver list, at the
core's commit), with coin slots, not devices, not BIOSes, not mechanical, runnable. For each set:

  class    lightgun > driving > dial > trackball > twinstick > analog > keypad / mahjong /
           gambling > stick + buttons ("neogeo" when the source file's base name is neogeo or
           neopcb, "stick" with a joystick, "buttons" with buttons only, "none")
  players  <input players>
  ways     the player 1 joystick's ways (8, 4, 2; 0 for none)
  buttons  "N" when N is the highest BUTTONn index (joy and stick controls report that), "~N" when
           N is only a count (every other control type: infoxml.cpp writes a count there, so the
           buttons' positions are not known), "0" for none
  parent   cloneof, else "" (romof names a BIOS, which is not a parent for the table)
  profileParent  the driver's parent as libretro MAME's Input_Binding compares it: cloneof, else
           romof (a BIOS), else ""
  source   the source file ("capcom/cps1.cpp")

Data only: nothing from the XML is run.
"""
import json
import os
import re
import sys
import xml.etree.ElementTree as ET
import zipfile

NEOGEO_SOURCES = ("neogeo", "neopcb")


def parse_flt(text):
    """(sources, excluded sets) from arcade.flt: a "dir/file.cpp" line includes that source, a
    "-set" line drops one machine; "//" starts a comment."""
    sources, excluded = set(), set()
    for raw in text.splitlines():
        line = raw.split("//", 1)[0].strip()
        if not line:
            continue
        if line.startswith("-"):
            excluded.add(line[1:].strip().lower())
        elif line.endswith((".cpp", ".c")):
            sources.add(line)
    return sources, excluded


def source_base(source):
    """"snk/neogeo.cpp" -> "neogeo" (core_filename_extract_base(source, true))."""
    base = source.replace("\\", "/").rsplit("/", 1)[-1]
    return base.rsplit(".", 1)[0] if "." in base else base


def classify(controls, source):
    """(class, ways, buttons) of one machine from its <control> attribute dicts."""
    p1 = [c for c in controls if c.get("player") in (None, "1")]
    types = [c.get("type") for c in p1]
    tset = set(types)
    joys = [c for c in p1 if c.get("type") in ("joy", "doublejoy", "triplejoy", "stick")]
    ways = 0
    for c in p1:
        if c.get("type") in ("joy", "doublejoy", "triplejoy"):
            try:
                ways = int(c.get("ways", "0").split("|")[0] or 0)
            except ValueError:
                ways = 0
            break
    # joy and stick: the highest BUTTONn index; any other type: a plain count.
    index = max([int(c.get("buttons", "0") or 0) for c in joys] + [0])
    count = max([int(c.get("buttons", "0") or 0) for c in p1 if c not in joys] + [0])
    if index:
        buttons = str(index)
    elif count:
        buttons = "~%d" % count
    else:
        buttons = "0"
    if "lightgun" in tset:
        cls = "lightgun"
    elif "pedal" in tset:
        cls = "driving"
    elif tset & {"dial", "paddle"}:
        cls = "dial"
    elif "trackball" in tset:
        cls = "trackball"
    elif "doublejoy" in tset or "triplejoy" in tset or types.count("joy") >= 2:
        cls = "twinstick"
    elif tset & {"stick", "positional"}:
        cls = "analog"
    elif tset & {"keypad", "keyboard"} and "joy" not in tset:
        cls = "keypad"
    elif tset & {"mahjong", "hanafuda"}:
        cls = "mahjong"
    elif "gambling" in tset:
        cls = "gambling"
    elif source_base(source) in NEOGEO_SOURCES:
        cls = "neogeo"
    elif "joy" in tset:
        cls = "stick"
    elif "only_buttons" in tset or buttons != "0":
        cls = "buttons"
    elif "mouse" in tset:
        cls = "trackball"
    else:
        cls = "none"
    return cls, ways, buttons


def open_listxml(path):
    if path.endswith(".zip"):
        z = zipfile.ZipFile(path)
        names = [n for n in z.namelist() if n.endswith(".xml")]
        if len(names) != 1:
            sys.exit("mame_listxml: %s holds %d XML files, expected 1" % (path, len(names)))
        return z.open(names[0])
    return open(path, "rb")


def scan(listxml, flt_text):
    """{set: record} for the kept machines, and the listxml's build ("0.289 (mame0289)")."""
    sources, excluded = parse_flt(flt_text)
    games, build = {}, ""
    with open_listxml(listxml) as f:
        for ev, el in ET.iterparse(f, events=("start", "end")):
            if ev == "start":
                if el.tag == "mame":
                    build = el.get("build", "")
                continue
            if el.tag != "machine":
                continue
            name = (el.get("name") or "").lower()
            source = el.get("sourcefile") or ""
            inp = el.find("input")
            keep = (re.fullmatch(r"[a-z0-9_]{1,64}", name) and source in sources and name not in excluded
                    and el.get("isdevice") != "yes" and el.get("isbios") != "yes"
                    and el.get("ismechanical") != "yes" and el.get("runnable") != "no"
                    and inp is not None and inp.get("coins") not in (None, "0"))
            if keep:
                controls = [dict(c.attrib) for c in inp.findall("control")]
                cls, ways, buttons = classify(controls, source)
                cloneof = (el.get("cloneof") or "").lower()
                romof = (el.get("romof") or "").lower()
                games[name] = {
                    "class": cls, "players": int(inp.get("players", "1") or 1), "ways": ways, "buttons": buttons,
                    "parent": cloneof, "profileParent": cloneof or romof, "source": source,
                }
            el.clear()
    return games, build


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with open(sys.argv[2], encoding="utf-8") as f:
        games, build = scan(sys.argv[1], f.read())
    json.dump({"build": build, "games": games}, sys.stdout, sort_keys=True)
    sys.stdout.write(os.linesep)


if __name__ == "__main__":
    main()
