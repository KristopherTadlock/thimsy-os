#!/usr/bin/env python3
"""Rebuilds the GammaOS ROM pack (roms.tar.xz) from mods/bundled-roms.txt.

  bundled_roms.py [--root=PREFIX] [--device-root=PATH] [--installs=FILE] LIST IN_TAR OUT_TAR CACHE_DIR LICENSES_DIR LOCAL_DIR [MEDIA_LIST [nano]]

OUT_TAR is xz-compressed when its name ends in .xz, and a plain tar otherwise.

The Android build rebuilds GammaOS's pack with the defaults. The Linux build
(linux/build.sh, W40-D9b) passes IN_TAR "-", no pack: the pack's folders and
systeminfo files are not there, and the "upstream" games, whose only source is
that pack, are left out with their media (named in the output). Folders get
mode 0755 and files 0644, owned by root. --root is where ROMs/ and ES-DE/ go in
the archive ("sdcard/" by default; "" puts them at its top) and --device-root
where Nano finds them, as its box art index names them ("/data/media/0/" by
default; Linux passes "@GAMES@/", which the first boot replaces with the games
drive's folder).

Keeps the pack's folders and systeminfo files, keeps only the "upstream" games
the list names, adds each "add" game after checking its sha256, copies each
"tree" folder out of an archive after checking the archive's sha256, adds each
"local" file from LOCAL_DIR, and creates each "folder" line's folder. A line with
base=nano is only for the 1.4.4 (Nano) base, base=1.2 only for the 1.2 base.

A line with needs=dolphin or needs=azahar ships only when the build installs that emulator, as
--installs=FILE says: the file naming what it installs, Android's
added-apps.txt or Linux's build-time defconfig (NEEDS has what counts in each).
Without it the game, its license file and its media are left out, and so are a
system folder with nothing else to hold and the pack's files in it. Without
--installs every line ships.
Every game gets its license file from LICENSES_DIR: "<path>.license.txt", a
"tree" folder's own LICENSE.txt, or a LICENSE.txt in the game's folder.

With MEDIA_LIST (pack-in-media.txt), each game's box art, screenshot, title
screen and marquee (downloaded and checked the same way, or from pack-in-art/
next to the list) are added with ES-DE game lists holding its details, in /sdcard/ES-DE where the ES-DE theme and ES-DE read them; with
"nano" as well, Nano's own box art index (/data/system/nano_scrape/index.json)
lists them too, for its other themes.

Downloaded files are cached in CACHE_DIR by sha256, and each download by its
address. A cached download that is not what the list asks for is fetched again
once: the file at an address may have been replaced since the last build.
"""

import contextlib
import copy
import hashlib
import io
import json
import lzma
import os
import posixpath
import re
import subprocess
import sys
import tarfile
import zipfile
import zlib
from xml.sax.saxutils import escape

ROMS = "sdcard/ROMs/"
ESDE = "sdcard/ES-DE/"
NANO_SCRAPE = "data/system/nano_scrape"
# Where Nano finds the files at run time (it scans /data/media/0 first).
DEVICE_ROMS = "/data/media/0/ROMs/"
DEVICE_ESDE = "/data/media/0/ES-DE/"
# Played by the ScummVM app, a ScummVM game is listed under Nano's own file for it (nano/NanoScummvmList.h
# mirrorDir), named after its title.
SCUMMVM_LIST = "/data/system/nano_scummvm/org.scummvm.scummvm/scummvm/"
MEDIA_DIRS = {"cover": "covers", "screenshot": "screenshots", "titlescreen": "titlescreens", "marquee": "marquees"}
MEDIA_FIELDS = ("title", "developer", "publisher", "released", "genre", "players", "desc")
PACK_FILES = re.compile(r"(^|/)(systeminfo\.txt|systems\.txt|\.nomedia)$")
FIELDS = {"license", "url", "sha256", "member", "base", "needs"}
# needs=: what in an --installs file says that the emulator is installed: its app's line in
# added-apps.txt, or its package selected in a Buildroot defconfig.
NEEDS = {
    "dolphin": (r"^apk .*  package=org\.dolphinemu\.dolphinemu(  |\s*$)",
                r"^BR2_PACKAGE_(THIMSY_|LIBRETRO_)?DOLPHIN(_EMU)?=y\s*$"),
    "azahar": (r"^apk .*  package=org\.azahar_emu\.azahar(  |\s*$)",
               r"^BR2_PACKAGE_(THIMSY_|LIBRETRO_)?(AZAHAR|CITRA)=y\s*$"),
}
# What reading a damaged archive raises, or a web page saved in an archive's place.
ARCHIVE_ERRORS = (EOFError, KeyError, OSError, tarfile.TarError, zipfile.BadZipFile, zlib.error, lzma.LZMAError)


def parse(path):
    entries = []
    for number, line in enumerate(open(path, encoding="utf-8"), 1):
        line = line.rstrip("\n")
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        try:
            kind, target, *pairs = re.split(r"\s{2,}", line.strip())
            fields = dict(pair.split("=", 1) for pair in pairs)
        except ValueError:
            sys.exit(f"{path}:{number}: can't parse: {line}")
        if not fields.keys() <= FIELDS:
            # A misspelt base= would otherwise ship the line on both bases.
            sys.exit(f"{path}:{number}: unknown field {', '.join(sorted(fields.keys() - FIELDS))}: {line}")
        if fields.get("base", "nano") not in ("nano", "1.2"):
            sys.exit(f"{path}:{number}: base= must be nano or 1.2: {line}")
        if "needs" in fields and fields["needs"] not in NEEDS:
            # An unknown name would otherwise leave the game out of every build.
            sys.exit(f"{path}:{number}: needs= must be one of {', '.join(NEEDS)}: {line}")
        if kind == "folder":
            entries.append((kind, target, fields))
            continue
        if kind not in ("upstream", "add", "tree", "local") or "license" not in fields:
            sys.exit(f"{path}:{number}: can't parse: {line}")
        if kind in ("add", "tree") and not {"url", "sha256"} <= fields.keys():
            sys.exit(f"{path}:{number}: {kind} needs url= and sha256=")
        if kind == "tree" and "member" not in fields:
            sys.exit(f"{path}:{number}: tree needs member=")
        entries.append((kind, target, fields))
    return entries


def sha256(data):
    return hashlib.sha256(data).hexdigest()


class BadDownload(Exception):
    """A download that is not what the list asks for."""


def download(url, cache):
    path = os.path.join(cache, "download-" + sha256(url.encode()))
    if not os.path.exists(path):
        # A server that stops sending is given up after a minute, not waited for all night.
        subprocess.run(["curl", "-fsSL", "--retry", "3", "--connect-timeout", "30", "--speed-limit", "1000",
                        "--speed-time", "60", "-o", path + ".partial", url], check=True)
        os.replace(path + ".partial", path)
    return path


def checked_download(target, url, cache, read):
    """READ(path of URL's download), which raises BadDownload for a wrong one. An earlier build's
    download may be an older file from the same address, so that one is fetched again before giving up."""
    cached = os.path.exists(os.path.join(cache, "download-" + sha256(url.encode())))
    while True:
        path = download(url, cache)
        try:
            return read(path)
        except BadDownload as e:
            # Otherwise the bad download would be reused, and fail, on every later build.
            os.remove(path)
            if not cached:
                sys.exit(f"{target}: {e} (download deleted from the cache)")
        print(f"{target}: the cached download is not the file the list asks for; downloading it again", flush=True)
        cached = False


def read_member(path, member):
    """The data of MEMBER in the archive at PATH, or the whole file without one."""
    if member is None:
        with open(path, "rb") as f:
            return f.read()
    try:
        if zipfile.is_zipfile(path):
            with zipfile.ZipFile(path) as archive:
                return archive.read(member)
        with tarfile.open(path) as archive:
            for info in archive.getmembers():
                if not info.isdir() and (info.name == member or info.name.endswith("/" + member)):
                    return archive.extractfile(info).read()
    except ARCHIVE_ERRORS as e:
        raise BadDownload(f"can't read {member} from the download: {e}") from e
    raise BadDownload(f"no {member} in the download")


def fetch(target, fields, cache):
    want = fields["sha256"]
    cached = os.path.join(cache, want)
    if os.path.exists(cached):
        with open(cached, "rb") as f:
            data = f.read()
        if sha256(data) == want:
            return data

    def read(path):
        data = read_member(path, fields.get("member"))
        if sha256(data) != want:
            raise BadDownload(f"sha256 is {sha256(data)}, expected {want}")
        return data

    data = checked_download(target, fields["url"], cache, read)
    with open(cached, "wb") as f:
        f.write(data)
    return data


def fetch_tree(target, fields, cache):
    """Returns {path: data} for the files under member= in the archive."""
    def read(path):
        with open(path, "rb") as f:
            if sha256(f.read()) != fields["sha256"]:
                raise BadDownload("archive sha256 doesn't match")
        return path

    prefix = fields["member"].rstrip("/") + "/"
    with zipfile.ZipFile(checked_download(target, fields["url"], cache, read)) as archive:
        files = {
            target.rstrip("/") + "/" + name[len(prefix):]: archive.read(name)
            for name in archive.namelist()
            if name.startswith(prefix) and not name.endswith("/")
        }
    if not files:
        sys.exit(f"{target}: nothing under {prefix} in the archive")
    return files


def check_names(names):
    """Stops at a name that a games card can't hold. The games go onto exFAT (Linux's first boot copies
    them there, and leaves out Nano's box art index when one fails), where some characters are refused
    and two names that differ only in case are one file. A name from a tree's archive must also stay
    inside the tree's folder."""
    seen = {}
    for name in names:
        if re.search(r'[\x00-\x1f"*:<>?\\|]', name) or {"", ".", ".."} & set(name.split("/")):
            sys.exit(f"{name!r}: a games card can't hold this name")
        other = seen.setdefault(name.casefold(), name)
        if other != name:
            sys.exit(f"{name} and {other}: one file on a games card")


def parse_media(path, games):
    """Returns {game: {field: value}} from MEDIA_LIST, each image as {url, sha256, license}."""
    media, game = {}, None
    for number, line in enumerate(open(path, encoding="utf-8"), 1):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            game = line[1:-1]
            if game not in games:
                sys.exit(f"{path}:{number}: {game} isn't a game in the bundled list")
            media[game] = {}
            continue
        key, sep, value = (part.strip() for part in line.partition("="))
        if game is None or not sep or key not in MEDIA_FIELDS + tuple(MEDIA_DIRS):
            sys.exit(f"{path}:{number}: can't parse: {line}")
        if key in MEDIA_DIRS:
            fields = dict(pair.split("=", 1) for pair in re.split(r"\s{2,}", value))
            if "license" not in fields or not ({"url", "sha256"} <= fields.keys() or "file" in fields):
                sys.exit(f"{path}:{number}: {key} needs license= and url= with sha256=, or file=")
            value = fields
        media[game][key] = value
    return media


def image_ext(target, data):
    if data.startswith(b"\x89PNG\r\n\x1a\n"):
        return ".png"
    if data.startswith(b"\xff\xd8\xff"):
        return ".jpg"
    sys.exit(f"{target}: not a PNG or JPEG image")


def media_files(media, cache, art_dir, nano, esde=ESDE, device_roms=DEVICE_ROMS, device_esde=DEVICE_ESDE):
    """Returns {tar path: data} for the ES-DE game lists and media, and Nano's index."""
    files, lists, index = {}, {}, []
    for game, info in sorted(media.items()):
        system, rel = game.split("/", 1)
        # ES-DE keeps a game's media under the same subfolders as the game (covers/Game/EBOOT.png
        # for psp/Game/EBOOT.PBP); a game in its own folder is also named after the folder.
        names = [os.path.splitext(rel)[0]] + ([rel.split("/")[0]] if "/" in rel else [])
        paths = {}
        for kind, folder in MEDIA_DIRS.items():
            if kind not in info:
                continue
            if "file" in info[kind]:
                data = open(os.path.join(art_dir, info[kind]["file"]), "rb").read()
            else:
                data = fetch(f"{game} {kind}", info[kind], cache)
            ext = image_ext(f"{game} {kind}", data)
            for name in names:
                files[f"{esde}downloaded_media/{system}/{folder}/{name}{ext}"] = data
            paths[kind] = f"{device_esde}downloaded_media/{system}/{folder}/{names[0]}{ext}"
        released = info.get("released", "")
        if released and not re.fullmatch(r"\d{4}(-\d{2}-\d{2})?", released):
            sys.exit(f"{game}: released must be YYYY or YYYY-MM-DD")
        lists.setdefault(system, []).append((rel, info))
        entry = {"rom": device_roms + game, "scraper": "pack-in", "when": 0}
        for key, field in (("cover", "box"), ("screenshot", "fan")):
            if key in paths:
                entry[field] = paths[key]
        for key, field in (("title", "title"), ("desc", "desc"), ("genre", "genre"), ("players", "players"),
                           ("released", "date"), ("developer", "dev"), ("publisher", "pub")):
            if info.get(key):
                entry[field] = info[key]
        index.append(entry)
        if system == "scummvm":
            index.append({**entry, "rom": f"{SCUMMVM_LIST}{info.get('title') or names[0]}.scummvm"})
    for system, games in lists.items():
        lines = ['<?xml version="1.0"?>', "<gameList>"]
        for rel, info in sorted(games):
            lines += ["\t<game>", f"\t\t<path>./{escape(rel)}</path>"]
            released = info.get("released", "")
            if released:
                released = (released.replace("-", "") + "0101")[:8] + "T000000"
            for key, tag, value in (("title", "name", info.get("title")), ("desc", "desc", info.get("desc")),
                                    ("released", "releasedate", released),
                                    ("developer", "developer", info.get("developer")),
                                    ("publisher", "publisher", info.get("publisher")),
                                    ("genre", "genre", info.get("genre")), ("players", "players", info.get("players"))):
                if value:
                    lines.append(f"\t\t<{tag}>{escape(value)}</{tag}>")
            lines.append("\t</game>")
        lines.append("</gameList>")
        files[f"{esde}gamelists/{system}/gamelist.xml"] = ("\n".join(lines) + "\n").encode()
    if nano:
        text = json.dumps({"version": 2, "items": index}, indent=2, ensure_ascii=False) + "\n"
        files[f"{NANO_SCRAPE}/index.json"] = text.encode()
    return files


def license_for(target, licenses, folder=False):
    candidates = [target + ".license.txt"] + [posixpath.join(target, "LICENSE.txt")] * folder
    for candidate in candidates + [posixpath.join(posixpath.dirname(target), "LICENSE.txt")]:
        path = os.path.join(licenses, candidate)
        if os.path.exists(path):
            return candidate, open(path, "rb").read()
    sys.exit(f"{target}: no license file in {licenses}")


def installed(paths):
    """The NEEDS names the files at PATHS install."""
    text = ""
    for path in paths:
        with open(path, encoding="utf-8") as f:
            text += f.read() + "\n"
    return {name for name, patterns in NEEDS.items() if any(re.search(p, text, re.M) for p in patterns)}


def options(argv):
    """The --root=, --device-root= and --installs= options, then the positional arguments."""
    root, device_root, installs, rest = "sdcard/", "/data/media/0/", [], []
    for arg in argv:
        if arg.startswith("--root="):
            root = arg[len("--root="):]
        elif arg.startswith("--device-root="):
            device_root = arg[len("--device-root="):]
        elif arg.startswith("--installs="):
            installs.append(arg[len("--installs="):])
        else:
            rest.append(arg)
    for name, value in (("--root", root), ("--device-root", device_root)):
        if value and not value.endswith("/"):
            sys.exit(f"{name} must end in / (or be empty for --root)")
    if not device_root:
        sys.exit("--device-root must not be empty")
    if len(rest) < 6:
        sys.exit(__doc__)
    return root, device_root, installs, rest


def main():
    root, device_root, installs, args = options(sys.argv[1:])
    list_path, in_tar, out_tar, cache, licenses, local = args[:6]
    media_path = args[6] if len(args) > 6 else None
    nano = args[7:8] == ["nano"]
    roms, esde = root + "ROMs/", root + "ES-DE/"
    no_pack = in_tar == "-"
    os.makedirs(cache, exist_ok=True)
    base = "nano" if nano else "1.2"
    entries = [e for e in parse(list_path) if e[2].get("base", base) == base]
    upstream = {target for kind, target, _ in entries if kind == "upstream"}
    left_out = []
    if no_pack:
        # Their only source is the pack: left out, with their media.
        left_out = sorted(upstream)
        entries = [e for e in entries if e[0] != "upstream"]
        upstream = set()
    # Games whose emulator the build does not install are left out, with their media.
    have = installed(installs) if installs else set(NEEDS)
    unplayable = {target: fields["needs"] for _, target, fields in entries if fields.get("needs", None) not in (None, *have)}
    entries = [e for e in entries if e[1] not in unplayable]
    upstream -= set(unplayable)
    # Their system folders go too where nothing else is listed for them.
    listed = {target.split("/")[0] for _, target, _ in entries}
    emptied = {target.split("/")[0] for target in unplayable} - listed

    files = {}
    folders = [target for kind, target, _ in entries if kind == "folder"]
    entries = [entry for entry in entries if entry[0] != "folder"]
    for kind, target, fields in entries:
        if kind == "add":
            files[target] = fetch(target, fields, cache)
        elif kind == "tree":
            files.update(fetch_tree(target, fields, cache))
            target = target.rstrip("/")
        elif kind == "local":
            files[target] = open(os.path.join(local, target), "rb").read()
        name, text = license_for(target, licenses, kind == "tree")
        files[name] = text
    extra = {}
    if media_path:
        games = {target for kind, target, _ in entries} | upstream
        art_dir = os.path.join(os.path.dirname(media_path), "pack-in-art")
        media = parse_media(media_path, games | set(left_out) | set(unplayable))
        media = {game: info for game, info in media.items() if game not in left_out and game not in unplayable}
        extra = media_files(media, cache, art_dir, nano, esde,
                            device_root + "ROMs/", device_root + "ES-DE/")

    check_names([roms + name.rstrip("/") for name in [*files, *folders]] + list(extra))

    kept, removed = set(), []
    if out_tar.endswith(".xz"):
        sink = lzma.open(out_tar, "wb", preset=9 | lzma.PRESET_EXTREME)
    else:
        sink = open(out_tar, "wb")
    if no_pack:
        # No pack to copy folders and files from: root's, 0755 and 0644.
        epoch = int(os.environ.get("SOURCE_DATE_EPOCH", "0"))
        templates = []
        for name, typ, mode in ((roms.rstrip("/"), tarfile.DIRTYPE, 0o755), (roms + "file", tarfile.REGTYPE, 0o644)):
            info = tarfile.TarInfo(name)
            info.type, info.mode, info.uid, info.gid, info.uname, info.gname, info.mtime = \
                typ, mode, 0, 0, "root", "root", epoch
            templates.append(info)
    src_ctx = contextlib.nullcontext([]) if no_pack else tarfile.open(in_tar)
    with src_ctx as src, sink:
        with tarfile.open(fileobj=sink, mode="w", format=tarfile.GNU_FORMAT) as out:
            dirs, file_template = {}, None
            if no_pack:
                # The folders above ROMs/ (sdcard/ for Android's layout) first.
                for depth in range(1, roms.count("/")):
                    info = copy.copy(templates[0])
                    info.name = "/".join(roms.split("/")[:depth])
                    out.addfile(info)
                    dirs[info.name] = info
                out.addfile(templates[0])
                dirs[templates[0].name] = templates[0]
                file_template = templates[1]
            for info in src:
                rel = info.name[len(roms):] if info.name.startswith(roms) else None
                if rel is not None and rel.rstrip("/").split("/")[0] in emptied:
                    if not info.isdir():
                        removed.append(rel)
                elif info.isdir():
                    out.addfile(info)
                    dirs[info.name.rstrip("/")] = info
                elif rel in upstream or PACK_FILES.search(info.name):
                    out.addfile(info, src.extractfile(info))
                    kept.add(rel)
                    file_template = file_template or info
                else:
                    removed.append(rel or info.name)

            missing = upstream - kept
            if missing:
                sys.exit(f"upstream games not in the pack: {', '.join(sorted(missing))}")

            dir_template = dirs[roms.rstrip("/")]
            top = root.count("/") + 1    # the depth of ROMs/ and ES-DE/ themselves
            for rel, data in sorted(files.items()) + [(folder + "/", None) for folder in folders]:
                parts = (roms + rel).split("/")
                for depth in range(top, len(parts)):
                    folder = "/".join(parts[:depth])
                    if folder not in dirs:
                        info = tarfile.TarInfo(folder)
                        for attr in ("type", "mode", "uid", "gid", "uname", "gname", "mtime"):
                            setattr(info, attr, getattr(dir_template, attr))
                        out.addfile(info)
                        dirs[folder] = info
                if data is None:
                    continue
                info = tarfile.TarInfo(roms + rel)
                for attr in ("mode", "uid", "gid", "uname", "gname", "mtime"):
                    setattr(info, attr, getattr(file_template, attr))
                info.size = len(data)
                out.addfile(info, io.BytesIO(data))

            # ES-DE's folders are made like the ROMs folders. Nano's index is root's alone; only its
            # own folder is in the archive, so /data and /data/system keep their owners and modes.
            for path, data in sorted(extra.items()):
                nano_file = path.startswith(NANO_SCRAPE + "/")
                parts = path.split("/")
                for depth in range(1 if nano_file else top, len(parts)):
                    folder = "/".join(parts[:depth])
                    if folder in dirs or (nano_file and folder != NANO_SCRAPE):
                        continue
                    info = tarfile.TarInfo(folder)
                    for attr in ("type", "mode", "uid", "gid", "uname", "gname", "mtime"):
                        setattr(info, attr, getattr(dir_template, attr))
                    if nano_file:
                        info.mode, info.uid, info.gid, info.uname, info.gname = 0o700, 0, 0, "root", "root"
                    out.addfile(info)
                    dirs[folder] = info
                info = tarfile.TarInfo(path)
                for attr in ("mode", "uid", "gid", "uname", "gname", "mtime"):
                    setattr(info, attr, getattr(file_template, attr))
                if nano_file:
                    info.mode, info.uid, info.gid, info.uname, info.gname = 0o600, 0, 0, "root", "root"
                info.size = len(data)
                out.addfile(info, io.BytesIO(data))

    games = [target for _, target, _ in entries]
    print(f"bundled {len(games)} game files ({len(upstream)} from upstream), "
          f"removed {len(removed)} upstream files"
          + (f", added art and details for {len(media)} games"
             if media_path else ""))
    for rel in removed:
        print(f"  removed {rel}")
    for game in left_out:
        print(f"  left out {game}: its only source is GammaOS's pack")
    for game, need in sorted(unplayable.items()):
        print(f"  left out {game}: the build does not install {need}")


if __name__ == "__main__":
    main()
