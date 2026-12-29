#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Merge each installed port's gameinfo.xml into <ports>/gamelist.xml (W40-D10).

The file sits with the ports in ROCKNIX's place (docs/linux/research/
portmaster.md section 4) for Nano's ports playlist, which reads it before
ES-DE's gamelists/ports/gamelist.xml (PlatformSystem::gamelist; ES-DE's
entry wins for a game both list). Nano shows each port's own picture, found
by its <image> here (nano/NanoPlatformArt.h): the cover in the folder it is
in, else the picture itself, else the screenshot. So a port whose
gameinfo.xml names no picture, or one that is not there, gets the cover or
the screenshot its folder has. No picture is copied or changed. Paths stay
relative (./<Name>.sh, covers relative to the ports folder) so the list
follows the card. Existing entries keep unknown tags
and the user's edits (favourites, play counts): only the fields
gameinfo.xml owns are refreshed, and a field it gives empty is cleared.
Entries whose script is gone are kept, as the user's own. A malformed
gameinfo.xml is reported and its port still listed bare; a malformed
gamelist is left alone. The merge never destroys a list it cannot read.

Usage: gamelist-merge.py [ports-dir]   (default /storage/ports)
"""
import os
import re
import stat
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path
from xml.parsers import expat

FIELDS = ("name", "image", "desc", "releasedate", "developer", "publisher",
          "players", "genre")
# The same ports folder under its other names: /roms/ports is the image's
# link to /storage/ports, so an entry or cover written against either
# spelling names a file in this folder.
ALIASES = ("/roms/ports", "/storage/ports")
# A gameinfo.xml or gamelist past this is not one: refuse it rather than
# spend the card's memory on a downloaded port's XML.
MAX_GAMEINFO = 1 << 20
MAX_GAMELIST = 8 << 20
# What XML cannot hold: control characters, and the stand-ins Python gives a
# file name's bytes that are not UTF-8 (a file from an old FTP server, say).
NOT_XML = re.compile("[\x00-\x1f\ud800-\udfff\ufffe\uffff]")


def parse_xml(path: Path, limit: int):
    """One XML file's root, comments and processing instructions kept (the
    user's notes in a gamelist survive a merge). A document type is
    refused outright: neither file needs one, and its entities are the
    classic expansion attack on a parser. Raises ET.ParseError or OSError."""
    with open(path, "rb") as f:
        data = f.read(limit + 1)
    if len(data) > limit:
        raise ET.ParseError(f"over {limit} bytes")
    # The refusal is the parser's, not a byte pattern's: a UTF-16 file (BOM
    # or encoding=) spells <!DOCTYPE in bytes no ASCII pattern matches, and
    # expat would expand its internal entities. A first expat pass raises
    # on any document type, in whatever encoding, before ElementTree (the
    # same expat) builds the tree; a comment or CDATA merely mentioning a
    # doctype is not one and passes.
    def refuse_doctype(*_args):
        raise ET.ParseError("a document type is not allowed here")
    checker = expat.ParserCreate()
    checker.StartDoctypeDeclHandler = refuse_doctype
    checker.EntityDeclHandler = refuse_doctype
    try:
        checker.Parse(data, True)
    except (expat.ExpatError, ValueError, LookupError) as e:
        # ValueError and LookupError: an encoding the parser cannot read
        # (GBK, Shift-JIS). One port's file must not end the whole merge.
        raise ET.ParseError(str(e)) from e
    parser = ET.XMLParser(target=ET.TreeBuilder(insert_comments=True,
                                                 insert_pis=True))
    return ET.fromstring(data, parser=parser)


def local(tag):
    """An element tag without its namespace, if it has one."""
    return tag.rsplit("}", 1)[-1] if isinstance(tag, str) else ""


def child(game, field):
    for el in game:
        if local(el.tag) == field:
            return el
    return None


def games_in(root):
    """A gameinfo.xml's games: its root, or the root's children. A port with
    several scripts gives one for each."""
    if local(root.tag) == "game":
        return [root]
    return [el for el in root if local(el.tag) == "game"]


def script_named(game):
    """The script a gameinfo.xml's game names in its <path>, or ""."""
    path = child(game, "path")
    text = (path.text or "").strip() if path is not None else ""
    return Path(text).name


def squashed(name):
    """A script or folder name for matching a port to its folder:
    "Stardew Valley" and "stardewvalley" are the same port. Letters of every
    alphabet count, or all Japanese names would be the same one."""
    return "".join(c for c in name.casefold() if c.isalnum())


def gameinfo_index(ports: Path):
    """Every <folder>/gameinfo.xml under ports, by squashed folder name and
    by the scripts its <path>s name, in any case (a folder need not be named
    for its script at all). Unreadable files are indexed by folder only, so
    the merge can still report them against their port."""
    by_folder = {}   # squashed folder name -> (gameinfo.xml, its scripts:
                     # "" for a game without a <path>, None if unreadable)
    by_path = {}   # the name without its case -> [(the name, gameinfo.xml)]
    try:
        children = sorted(ports.iterdir())
    except OSError:
        return by_folder, by_path
    for folder in children:
        info = folder / "gameinfo.xml"
        # os.path's: False, not an error, for a folder that may not be read.
        if not os.path.isfile(info):
            continue
        try:
            names = [script_named(game)
                     for game in games_in(parse_xml(info, MAX_GAMEINFO))]
        except (ET.ParseError, OSError):
            names = None
        by_folder.setdefault(squashed(folder.name), (info, names))
        for name in names or ():
            if name:
                by_path.setdefault(name.casefold(), []).append((name, info))
    return by_folder, by_path


def gameinfo_for(ports: Path, script: Path, index):
    """The port's gameinfo.xml: the one whose <path> names the script, or in
    the folder named for the script (any case or spacing), else beside the
    script as <stem>.gameinfo.xml. The script's own folder goes before
    another's claim, as a port made from another's files can still name that
    other's script; only where the own file is for other scripts alone does
    another folder that spells this one exactly go first."""
    by_folder, by_path = index
    own = squashed(script.stem)
    found = []   # (rank, gameinfo.xml), the lowest rank wins
    for name, info in by_path.get(script.name.casefold(), ()):
        exact = name == script.name
        if own and squashed(info.parent.name) == own:
            found.append((0 if exact else 1, info))
        else:
            found.append((2 if exact else 4, info))
    if own and own in by_folder:
        info, names = by_folder[own]
        # Unreadable, it is still the port's: reported, and the port bare.
        found.append((1 if names is None or "" in names else 3, info))
    if found:
        return min(found, key=lambda f: f[0])[1]
    beside = ports / (script.stem + ".gameinfo.xml")
    return beside if beside.is_file() else None


def image_value(value, info: Path, ports: Path):
    """A cover path relative to the ports folder, or None to clear it.

    gameinfo.xml spells the cover against the ports folder
    (./celeste/cover.png) or its own folder (./cover.png); whichever file
    is there decides. An absolute path inside the ports folder, under any
    of its names, is made relative; one outside it, and a relative path
    climbing out, is not the port's cover and clears the field rather
    than pointing the list outside the ports."""
    # A .. part climbs out under either spelling: an absolute path under
    # the ports folder by prefix alone (/storage/ports/../../etc/passwd)
    # is no more inside it than a relative ../ is.
    if ".." in value.split("/"):
        return None
    roots = {str(ports), str(ports.resolve()), *ALIASES}
    if os.path.isabs(value):
        for root in roots:
            prefix = root.rstrip("/") + "/"
            if value.startswith(prefix):
                rel = value[len(prefix):]
                return "./" + rel if rel and _inside(ports / rel, ports) else None
        return None
    rel = value[2:] if value.startswith("./") else value
    if rel in ("", "."):
        return None
    if (ports / rel).is_file():
        return "./" + rel if _inside(ports / rel, ports) else None
    beside = info.parent / rel
    if beside.is_file():
        try:
            return "./" + str(beside.resolve().relative_to(ports.resolve()))
        except ValueError:
            return None
    # Not there (yet): kept as spelled, unless a link on the way already
    # leads out of the ports folder.
    return "./" + rel if _inside(ports / rel, ports) else None


def _inside(candidate: Path, ports: Path) -> bool:
    """Whether candidate, its links followed, stays in the ports folder:
    a cover spelled inside it but reached through a link out of it points
    the list outside just the same. A file not there yet resolves as far
    as its folders do."""
    try:
        candidate.resolve().relative_to(ports.resolve())
    except (ValueError, RuntimeError, OSError):
        return False
    return True


def picture_there(image, ports: Path) -> bool:
    """Whether a list's image is a file in the ports folder."""
    path = ports / (image or "")
    return bool(image) and os.path.isfile(path) and _inside(path, ports)


def folder_picture(info: Path, ports: Path):
    """The cover, else the screenshot, in a gameinfo.xml's own folder, as the
    list spells it, or None. Not for one beside its script: the ports folder
    is no port's own."""
    if info.parent == ports:
        return None
    for name in ("cover", "screenshot"):
        for ext in (".png", ".jpg", ".jpeg"):
            image = f"./{info.parent.name}/{name}{ext}"
            if picture_there(image, ports) and not NOT_XML.search(image):
                return image
    return None


def fields_from(info: Path, script: Path, ports: Path):
    """The fields gameinfo.xml owns: a value, or None for one it gives
    empty (cleared). A field it does not mention is not in the dict, so
    the existing entry keeps it. Of several games it is the one that names
    the script, else one that names none: never another script's."""
    games = games_in(parse_xml(info, MAX_GAMEINFO))
    if len(games) > 1:
        games = ([g for g in games if script_named(g) == script.name]
                 or [g for g in games
                     if script_named(g).casefold() == script.name.casefold()]
                 or [g for g in games if not script_named(g)])
    if not games:
        return {}
    game = games[0]
    out = {}
    for field in FIELDS:
        el = child(game, field)
        if el is None:
            continue
        value = "".join(el.itertext()).strip()
        if not value:
            out[field] = None
        elif field == "image":
            cover = image_value(value, info, ports)
            # The folder's name can come into it, and be one XML cannot hold.
            out[field] = None if cover and NOT_XML.search(cover) else cover
        else:
            out[field] = value
    return out


def entry_key(path_text, ports: Path):
    """The script an existing entry names, for matching it to a port:
    "./Celeste.sh", "Celeste.sh" and the ports folder's absolute
    spellings are one entry. Anything else keys by its whole text, so an
    entry for a game elsewhere is never folded into a port's."""
    text = path_text.strip()
    roots = {str(ports), str(ports.resolve()), *ALIASES}
    for root in roots:
        prefix = root.rstrip("/") + "/"
        if text.startswith(prefix) and "/" not in text[len(prefix):]:
            return text[len(prefix):]
    name = text[2:] if text.startswith("./") else text
    return name if "/" not in name else text


def merge(ports: Path) -> int:
    if not ports.exists():
        return 0
    if not ports.is_dir():
        print(f"gamelist-merge: {ports} is not a folder", file=sys.stderr)
        return 1
    gamelist = ports / "gamelist.xml"
    if gamelist.is_file():
        try:
            root = parse_xml(gamelist, MAX_GAMELIST)
            if local(root.tag) != "gameList":
                raise ET.ParseError("root is not gameList")
        except (ET.ParseError, OSError) as e:
            print(f"gamelist-merge: {gamelist} unreadable ({e}); left alone",
                  file=sys.stderr)
            return 1
    else:
        root = ET.Element("gameList")
    tree = ET.ElementTree(root)
    changed = False
    # A namespaced list is rewritten without the namespace: the readers
    # look for plain <game> and would find none of it.
    for el in root.iter():
        if isinstance(el.tag, str) and el.tag != local(el.tag):
            el.tag = local(el.tag)
            changed = True
    # One entry per script: duplicates (an absolute and a relative entry
    # for one port, say) fold into the first, keeping every tag the first
    # lacks, so a favourite on one and a play count on the other both stay.
    by_script = {}
    for game in [el for el in root if local(el.tag) == "game"]:
        path = child(game, "path")
        if path is None or not (path.text or "").strip():
            continue
        key = entry_key(path.text, ports)
        first = by_script.get(key)
        if first is None:
            by_script[key] = game
            continue
        have = {local(el.tag) for el in first}
        for el in list(game):
            if local(el.tag) not in have:
                first.append(el)
                have.add(local(el.tag))
        root.remove(game)
        changed = True
    index = gameinfo_index(ports)
    failed = False
    try:
        scripts = sorted(p for p in ports.iterdir()
                         if p.suffix.lower() == ".sh" and p.is_file()
                         and not p.name.startswith("."))
    except OSError as e:
        print(f"gamelist-merge: {ports} unreadable ({e})", file=sys.stderr)
        return 1
    for script in scripts:
        if NOT_XML.search(script.name):
            # Written, it would leave a list no later merge can read. Nano
            # still finds the port itself, by its file.
            print(f"gamelist-merge: {script.name!r} cannot be written in a "
                  "gamelist; left out", file=sys.stderr)
            continue
        rel = "./" + script.name
        info = gameinfo_for(ports, script, index)
        fields = {}
        if info is not None:
            try:
                fields = fields_from(info, script, ports)
            except (ET.ParseError, OSError) as e:
                # The port is still listed, bare or as it was: a broken
                # gameinfo.xml must not hide an installed port.
                print(f"gamelist-merge: {info} unreadable ({e}); "
                      f"{script.name} listed without it", file=sys.stderr)
                failed = True
        game = by_script.get(script.name)
        if game is None:
            game = ET.SubElement(root, "game")
            ET.SubElement(game, "path").text = rel
            by_script[script.name] = game
            changed = True
        else:
            path = child(game, "path")
            if path.text != rel:
                path.text = rel
                changed = True
        # No picture, or one that is not there: the port's own, if it has one.
        # The one the list has already, where gameinfo.xml names none, is the
        # player's: it stays while its file is there, in the ports folder or not.
        if info is not None:
            old = child(game, "image")
            listed = (old.text or "").strip() if old is not None else ""
            there = picture_there(fields["image"], ports) \
                if "image" in fields \
                else bool(listed) and os.path.isfile(ports / listed)
            own = None if there else folder_picture(info, ports)
            if own:
                fields["image"] = own
        # A field gameinfo.xml owns once, however many times an old entry
        # repeats it: the first stays, the rest are stale copies.
        for field in FIELDS:
            seen = False
            for el in list(game):
                if local(el.tag) != field:
                    continue
                if seen:
                    game.remove(el)
                    changed = True
                seen = True
        for field, value in fields.items():
            el = child(game, field)
            if value is None:
                if el is not None and field != "name":
                    game.remove(el)
                    changed = True
                continue
            if el is None:
                el = ET.SubElement(game, field)
            if el.text != value:
                el.text = value
                changed = True
        if not fields.get("name") and child(game, "name") is None:
            ET.SubElement(game, "name").text = script.stem
            changed = True
        elif fields.get("name") is None and "name" in fields:
            name = child(game, "name")
            if name is not None and name.text != script.stem:
                name.text = script.stem
                changed = True
    if changed or not gamelist.is_file():
        ET.indent(tree, space="  ")
        # A fresh name no port can have planted a link at, written and
        # synced before the rename, so a power cut leaves the old list or
        # the new one, never half of either. The old list's mode stays.
        try:
            mode = stat.S_IMODE(gamelist.stat().st_mode) \
                if gamelist.is_file() else 0o644
            fd, tmp_name = tempfile.mkstemp(dir=ports,
                                            prefix=".gamelist.xml.",
                                            suffix=".tmp")
            try:
                with os.fdopen(fd, "wb") as f:
                    tree.write(f, encoding="utf-8", xml_declaration=True)
                    f.flush()
                    os.fsync(f.fileno())
                os.chmod(tmp_name, mode)
                os.replace(tmp_name, gamelist)
            except BaseException:
                try:
                    os.unlink(tmp_name)
                except OSError:
                    pass
                raise
            try:
                dir_fd = os.open(ports, os.O_RDONLY)
                try:
                    os.fsync(dir_fd)
                finally:
                    os.close(dir_fd)
            except OSError:
                pass   # a plain-folder card need not sync a folder
        except OSError as e:
            print(f"gamelist-merge: {gamelist} not written ({e})",
                  file=sys.stderr)
            return 1
    return 1 if failed else 0


if __name__ == "__main__":
    if len(sys.argv) > 2:
        print(__doc__.strip().splitlines()[-1], file=sys.stderr)
        sys.exit(2)
    sys.exit(merge(Path(sys.argv[1]) if len(sys.argv) > 1
                   else Path("/storage/ports")))
