#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Merge each installed port's gameinfo.xml into <ports>/gamelist.xml (W40-D10).

Nano reads that file for the ports playlist, so a port's name, cover and
description come from its own gameinfo.xml. Paths stay relative (./<Name>.sh,
covers relative to the ports folder) so the list follows the card. Existing
entries keep unknown tags and the user's edits (favourites, play counts):
only the fields gameinfo.xml owns are refreshed. Entries whose script is
gone are kept, as the user's own. A malformed gameinfo.xml or gamelist is
left alone and reported; the merge never destroys a list it cannot read.

Usage: gamelist-merge.py [ports-dir]   (default /storage/ports)
"""
import os
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

FIELDS = ("name", "image", "desc", "releasedate", "developer", "publisher",
          "players", "genre")


def gameinfo_for(ports: Path, script: Path):
    """The port's gameinfo.xml: in the folder named for the script (any case),
    else beside the script as <stem>.gameinfo.xml."""
    stem = script.stem.lower()
    for child in sorted(ports.iterdir()):
        if child.is_dir() and child.name.lower() == stem:
            info = child / "gameinfo.xml"
            if info.is_file():
                return info
    beside = ports / (script.stem + ".gameinfo.xml")
    return beside if beside.is_file() else None


def fields_from(info: Path, ports: Path):
    root = ET.parse(info).getroot()
    game = root if root.tag == "game" else root.find("game")
    if game is None:
        return {}
    out = {}
    for field in FIELDS:
        el = game.find(field)
        if el is None or el.text is None or not el.text.strip():
            continue
        value = el.text.strip()
        if field == "image" and os.path.isabs(value):
            try:
                value = "./" + os.path.relpath(value, ports)
            except ValueError:
                pass
        out[field] = value
    return out


def merge(ports: Path) -> int:
    if not ports.is_dir():
        return 0
    gamelist = ports / "gamelist.xml"
    if gamelist.is_file():
        try:
            tree = ET.parse(gamelist)
            root = tree.getroot()
            if root.tag != "gameList":
                raise ET.ParseError("root is not gameList")
        except ET.ParseError as e:
            print(f"gamelist-merge: {gamelist} unreadable ({e}); left alone",
                  file=sys.stderr)
            return 1
    else:
        root = ET.Element("gameList")
        tree = ET.ElementTree(root)
    by_path = {}
    for game in root.findall("game"):
        path = game.findtext("path")
        if path:
            by_path[path.strip()] = game
    changed = False
    for script in sorted(ports.glob("*.sh")):
        rel = "./" + script.name
        info = gameinfo_for(ports, script)
        fields = {}
        if info is not None:
            try:
                fields = fields_from(info, ports)
            except ET.ParseError as e:
                print(f"gamelist-merge: {info} unreadable ({e}); skipped",
                      file=sys.stderr)
                continue
        game = by_path.get(rel)
        if game is None:
            game = ET.SubElement(root, "game")
            ET.SubElement(game, "path").text = rel
            by_path[rel] = game
            changed = True
        for field, value in fields.items():
            el = game.find(field)
            if el is None:
                el = ET.SubElement(game, field)
            if el.text != value:
                el.text = value
                changed = True
        if "name" not in fields and game.find("name") is None:
            ET.SubElement(game, "name").text = script.stem
            changed = True
    if not changed and gamelist.is_file():
        return 0
    ET.indent(tree, space="  ")
    tmp = gamelist.with_name(".gamelist.xml.tmp")
    tree.write(tmp, encoding="utf-8", xml_declaration=True)
    os.replace(tmp, gamelist)
    return 0


if __name__ == "__main__":
    sys.exit(merge(Path(sys.argv[1]) if len(sys.argv) > 1 else Path("/storage/ports")))
