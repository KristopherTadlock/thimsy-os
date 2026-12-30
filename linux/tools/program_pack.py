#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""Takes the programs out of a card's root and packs each into a file for the games drive (linux/docs/programs.md).

    program_pack.py split --root STAGE --table FILE --definitions DIR [--also TREE]... [--tier-build DIR]
                          --cache DIR --out DIR
    program_pack.py bundle --opt DIR --packins DIR --games-start MIB -o IMAGE --conf FILE --guard FILE

split (board/common/post-image.d/10-erofs.sh, on the unpacked root before any device's root is made):
1. The files. The table (tools/programs.json) names each program's by globs, all under usr/, where "*" stays in one
   folder, a folder means all in it, and "!" in front takes files out again. An entry whose id ends in "*" is one
   program for each file its glob finds (RetroArch's cores).
2. The libraries. A library in usr/lib goes when no file that stays needs it, by DT_NEEDED over any number of steps,
   and the table's "keep" does not name it (libraries opened by name). Each program that needs it gets a copy, and one
   whose "libraries" name it (what PortMaster's ports may need). One that nothing needs stays. --also names trees that
   belong to the system but are not in STAGE: the Bluetooth pack and Syncthing.
3. The checks. Nothing that stays (an ELF file, a "#!" script, a link) may need something that left, and no program
   may need a library that is neither in the system nor in its own file nor in those mounted with it (elf_deps.py).
4. The files, OUT/opt/<folder>/<id>-<hex>.img: an EROFS image and right behind it its dm-verity hash tree. The same
   tree gives the same bytes: nothing of the build's date, commit or release goes in. --cache keeps them by a digest of
   the tree and the pack options, and what this run did not use goes. A new one is read back and compared. A program
   with Java class archives ("classes" in the table) gets their time and is held against them (check_classes).
5. The list, programs.json and programs.sha256, in OUT and in STAGE's usr/share/thimsy.

bundle makes the raw area behind an image's partitions, from which a new card's first start copies the programs and the
free games, the text in front of it (the guard), and FILE with bundle.start, .size, .copy and .id for card-layout,
card_image.py and gpt_check.py.

mkfs.erofs and fsck.erofs come from PATH. Exit status: 0 done, 1 refused (each reason is named), 2 usage or a file that
cannot be read. Standard library only; Python 3.8 and later.
"""
from __future__ import annotations

import argparse
import fnmatch
import hashlib
import json
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import uuid
from concurrent.futures import ThreadPoolExecutor
from typing import Dict, Iterable, Iterator, List, NamedTuple, Optional, Set, Tuple

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import bt_pack  # noqa: E402
import elf_deps  # noqa: E402
import gpt_check  # noqa: E402

MIB = 1 << 20
BLOCK = 4096
FORMAT = 1
MKFS = ["mkfs.erofs"]
FSCK = ["fsck.erofs"]
# One fixed time for every file, or an unchanged program would change with each commit. In a Buildroot build it is not
# this one: mkfs.erofs 1.8.10 takes SOURCE_DATE_EPOCH, there the date of Buildroot's version, over its own -T (TODO.md).
PACK_TIME = 1767225600
PACK_OPTIONS = ("-zlz4hc,12", "-C65536", "-T%d", "--all-root")
ID = re.compile(r"[a-z0-9][a-z0-9_-]{0,47}\Z")
FOLDER = re.compile(r"[a-z0-9_-]+(/[a-z0-9_-]+)?\Z")
KINDS = ("program", "core", "data")
CORE_SUFFIX = "_libretro.so"
CORE_INFO = "usr/share/libretro/info"
LIST = "usr/share/thimsy/programs.json"
SUMS = "usr/share/thimsy/programs.sha256"
LIB_DIR = "usr/lib"
# The room a file takes on the games drive, at most: exFAT's cluster there.
CLUSTER = 128 << 10
# In front of the bundle, besides the copies: exFAT's tables on a 2 TB card, and a reserve.
TABLES_MIB, SPARE_MIB, BUNDLE_STEP_MIB = 72, 64, 4


class Refused(Exception):
    """One reason a line."""


def native(base: str, rel: str) -> str:
    return os.path.join(base, *rel.split("/")) if rel else base


# -- the table -------------------------------------------------------------------------------

class Program:
    def __init__(self, entry: dict, name: str = "") -> None:
        self.id: str = entry["id"]
        self.kind: str = entry["kind"]
        self.group: str = entry["group"]
        self.name: str = name or entry["name"]
        self.folder: str = entry["folder"]
        self.package: str = entry.get("package", "")
        self.classes: str = entry.get("classes", "")
        self.libraries: List[str] = list(entry.get("libraries", []))
        self.with_: List[str] = list(entry.get("with", []))
        self.files: Set[str] = set()         # its own, by the table; empty folders are among them
        self.libs: Dict[str, str] = {}       # copies out of usr/lib: path -> the same path in the root
        self.provides: List[str] = []


def read_table(path: str) -> dict:
    with open(path, encoding="utf-8") as f:
        table = json.load(f)
    bad = []
    seen = set()
    for e in table["programs"]:
        what = e.get("id", "?")
        for key in ("id", "kind", "group", "folder", "paths"):
            if not e.get(key):
                bad.append("%s has no %s" % (what, key))
        if what in seen:
            bad.append("%s is there twice" % what)
        seen.add(what)
        if not what.endswith("*") and (not ID.match(what) or not e.get("name")):
            bad.append("%s: not an id, or no name" % what)
        if e.get("kind") not in KINDS or not FOLDER.match(e.get("folder", "")):
            bad.append("%s: its kind or folder is not allowed" % what)
        for p in e.get("paths", []):
            bare = p[1:] if p.startswith("!") else p
            if not bare.startswith("usr/") or {"", ".", ".."} & set(bare.split("/")):
                bad.append("%s: %s is not under usr/" % (what, p))
    for e in table["programs"]:
        for other in e.get("with", []):
            if other not in seen:
                bad.append("%s goes with %s, which is not in the table" % (e["id"], other))
    if bad:
        raise Refused("\n".join("%s: %s" % (os.path.basename(path), b) for b in bad))
    return table


def matches(root: str, pattern: str) -> List[str]:
    """The paths under ROOT that PATTERN names; no link to a folder is entered."""
    found = [""]
    for part in pattern.split("/"):
        deeper = []
        for d in found:
            full = native(root, d)
            if os.path.islink(full) or not os.path.isdir(full):
                continue
            deeper += [(d + "/" if d else "") + n for n in os.listdir(full) if fnmatch.fnmatchcase(n, part)]
        found = deeper
    return sorted(found)


def below(root: str, rel: str) -> Iterator[str]:
    """REL itself when it is a file or a link, else every file, link and empty folder in it."""
    full = native(root, rel)
    if os.path.islink(full) or not os.path.isdir(full):
        yield rel
        return
    names = sorted(os.listdir(full))
    if not names:
        yield rel
    for n in names:
        yield from below(root, rel + "/" + n)


def select(root: str, patterns: Iterable[str]) -> Tuple[Set[str], List[str]]:
    """The files PATTERNS name, and the patterns that find nothing."""
    out: Set[str] = set()
    empty = []
    for p in patterns:
        found = matches(root, p[1:] if p.startswith("!") else p)
        if not found:
            empty.append(p)
        files = {f for m in found for f in below(root, m)}
        out = out - files if p.startswith("!") else out | files
    return out, empty


def core_programs(root: str, entry: dict, files: Set[str]) -> List[Program]:
    """A program for each core; names that differ in case alone are one (DoubleCherryGB and its link)."""
    cores: Dict[str, Program] = {}
    for rel in sorted(files):
        name = rel.rsplit("/", 1)[-1]
        if not name.endswith(CORE_SUFFIX):
            raise Refused("%s is not a core's file" % rel)
        stem = name[:-len(CORE_SUFFIX)]
        low = stem.lower()
        if low not in cores:
            title = stem
            for info in matches(root, "%s/*_libretro.info" % CORE_INFO):
                if info.rsplit("/", 1)[-1].lower() == low + "_libretro.info":
                    with open(native(root, info), encoding="utf-8", errors="replace") as f:
                        said = re.search(r'^\s*corename\s*=\s*"([^"]+)"', f.read(), re.M)
                    title = said.group(1) if said else title
                    break
            one = dict(entry, id=entry["id"][:-1] + low,
                       package=entry.get("package", "").replace("*", low.replace("_", "-")))
            cores[low] = Program(one, title)
            if not ID.match(cores[low].id):
                raise Refused("%s: %s is not an id" % (rel, cores[low].id))
        cores[low].files.add(rel)
        cores[low].provides.append("/" + rel)
    return list(cores.values())


def choose(root: str, table: dict) -> Tuple[List[Program], Set[str]]:
    """The programs with their own files, and the files that are deleted."""
    bad = []
    programs: List[Program] = []
    for e in table["programs"]:
        files, empty = select(root, e["paths"])
        bad += ["%s: nothing is named %s" % (e["id"], p) for p in empty]
        if e["id"].endswith("*"):
            programs += core_programs(root, e, files)
        else:
            programs.append(Program(e))
            programs[-1].files = files
    drop, empty = select(root, table.get("drop", []))
    bad += ["drop: nothing is named %s" % p for p in empty]
    drop |= select(root, table.get("drop_dev", []))[0]       # only a development system has these
    owner: Dict[str, str] = {}
    for who, files in [(p.id, p.files) for p in programs] + [("drop", drop)]:
        for f in sorted(files):
            if f in owner:
                bad.append("%s is in %s and in %s" % (f, owner[f], who))
            owner[f] = who
    ids = [p.id for p in programs]
    bad += ["%s is there twice" % i for i in sorted(set(ids)) if ids.count(i) > 1]
    bad += ["%s: its group %s is no program" % (p.id, p.group) for p in programs if p.group not in ids]
    if bad:
        raise Refused("\n".join(bad))
    return sorted(programs, key=lambda p: p.id), drop


# -- the libraries ---------------------------------------------------------------------------

class Tree:
    """What the files of a tree need: libraries by name, "#!" programs and links."""

    def __init__(self, root: str) -> None:
        self.root = root
        self.files: List[str] = []
        self.needs: Dict[str, List[str]] = {}
        self.runs: Dict[str, str] = {}
        self.links: Dict[str, str] = {}
        for top, dirs, names in os.walk(root):
            rel_top = os.path.relpath(top, root).replace(os.sep, "/")
            rel_top = "" if rel_top == "." else rel_top + "/"
            for n in names + [d for d in dirs if os.path.islink(os.path.join(top, d))]:
                rel, full = rel_top + n, os.path.join(top, n)
                self.files.append(rel)
                if os.path.islink(full):
                    self.links[rel] = os.readlink(full).replace(os.sep, "/")
                    continue
                if not os.path.isfile(full):
                    continue
                with open(full, "rb") as f:
                    head = f.read(256)
                if head[:4] == b"\x7fELF":
                    self.needs[rel] = bt_pack.elf_needed(full)
                elif head[:2] == b"#!":
                    self.runs[rel] = script_program(head)

    def follow(self, rel: str) -> List[str]:
        """REL and the links it leads through, down to the file; it stops where the tree has nothing more."""
        out = [rel]
        while out[-1] in self.links and len(out) < 16:
            to = self.links[out[-1]]
            to = to if to.startswith("/") else "/" + os.path.dirname(out[-1]) + "/" + to
            out.append(merged(os.path.normpath(to).replace(os.sep, "/").lstrip("/")))
        return out


def merged(rel: str) -> str:
    """bin, sbin and lib are links into usr/ in every Thimsy root."""
    return "usr/" + rel if rel.split("/", 1)[0] in ("bin", "sbin", "lib", "lib64") else rel


def script_program(head: bytes) -> str:
    """What a "#!" line starts: a path below the root, or a name env looks for."""
    words = head[2:].split(b"\n", 1)[0].decode("utf-8", "replace").split()
    if not words:
        return ""
    if words[0].rsplit("/", 1)[-1] != "env":
        return merged(words[0].lstrip("/"))
    names = [w for w in words[1:] if not w.startswith("-") and "=" not in w]
    return names[0] if names else ""


class Split(NamedTuple):
    moved: Dict[str, List[str]]     # library -> the programs that get it
    unneeded: List[str]             # libraries nothing needs; they stay
    problems: List[str]


def split_libraries(tree: Tree, also: List[Tree], programs: List[Program], drop: Set[str],
                    keep: List[str]) -> Split:
    """Gives each program its libraries (Program.libs), and says what would be left without its needs."""
    own = {f for p in programs for f in p.files}
    left = own | drop
    names: Dict[str, List[str]] = {}         # a library's name -> its link and file, by path
    movable: Set[str] = set()
    for rel in tree.files:
        folder, _, name = rel.rpartition("/")
        if folder == LIB_DIR and rel not in left and bt_pack.is_library(rel):
            names[name] = [r for r in tree.follow(rel) if r not in left]
            if not any(fnmatch.fnmatchcase(name, k) for k in keep):
                movable.add(rel)
    # A link's file is as movable as the link: one kept name keeps the whole chain.
    held = {r for n, chain in names.items() if "%s/%s" % (LIB_DIR, n) not in movable for r in chain}
    movable -= held

    def reach(files: Iterable[str], trees: Iterable[Tree] = (tree,)) -> Set[str]:
        """The libraries of the root that FILES need, with those they need themselves."""
        todo = [n for t in trees for f in files for n in t.needs.get(f, [])]
        got: Set[str] = set()
        done: Set[str] = set()
        while todo:
            n = todo.pop()
            if n in done:
                continue
            done.add(n)
            for r in names.get(n, []):
                got.add(r)
                todo += tree.needs.get(r, [])
        return got

    stay = [f for f in tree.needs if f not in left and f not in movable]
    needed = reach(stay)
    for t in also:
        needed |= reach(t.needs, [t])
    wants = {}
    for p in programs:
        named = {r for n in names for k in p.libraries if fnmatch.fnmatchcase(n, k) for r in names[n]}
        wants[p.id] = reach(p.files) | named | reach(named)
    used = needed.union(*wants.values())
    unneeded = sorted(f for f in movable if f not in tree.links and f not in used)
    needed |= reach(unneeded)
    moved: Dict[str, List[str]] = {}
    for p in programs:
        for f in sorted((wants[p.id] & movable) - needed):
            p.libs[f] = f
            moved.setdefault(f, []).append(p.id)
    gone = left | set(moved)
    # A second name of a file that left goes with it.
    for f in sorted(movable - gone):
        to = tree.follow(f)[-1]
        if f in tree.links and to in moved:
            for p in programs:
                if p.id in moved[to]:
                    p.libs[f] = f
            moved[f] = moved[to]
            gone.add(f)

    problems = []
    have = {f.rsplit("/", 1)[-1] for f in tree.files if f not in gone}
    lost = {f.rsplit("/", 1)[-1]: f for f in sorted(gone)}
    where = {i: p.id for p in programs for i in list(p.files) + list(p.libs)}
    for t in [tree] + also:
        inside = t is tree
        there = have if inside else have | {f.rsplit("/", 1)[-1] for f in t.files}
        for f, libs in sorted(t.needs.items()):
            if inside and f in gone:
                continue
            problems += ["/%s needs %s, which left with %s" % (f, n, where.get(lost[n], "drop"))
                         for n in libs if n in lost and n not in there]
        for f, what in sorted(t.runs.items()):
            if inside and f in gone or not what:
                continue
            paths = [what] if "/" in what else ["usr/bin/" + what, "usr/sbin/" + what]
            for path in paths:
                if set(tree.follow(path)) & gone:
                    problems.append("/%s is run by /%s, which left with %s"
                                    % (f, path, next(where.get(r, "drop") for r in tree.follow(path) if r in gone)))
                    break
    folders = {d for f in gone for d in parents(f)} - {d for f in tree.files if f not in gone for d in parents(f)}
    for f in sorted(set(tree.links) - gone):
        for to in tree.follow(f)[1:]:
            if to in gone or to in folders:
                problems.append("/%s is a link to /%s, which left" % (f, to))
                break
    return Split(moved, unneeded, problems)


def parents(rel: str) -> Iterator[str]:
    while "/" in rel:
        rel = rel.rsplit("/", 1)[0]
        yield rel


# -- one program's file ----------------------------------------------------------------------

def tree_digest(tree: str, options: Iterable[str]) -> str:
    """What the file is made from: every path with its mode and content or target, and the pack options."""
    h = hashlib.sha256(("\0".join(options) + "\n").encode())
    for top, dirs, names in os.walk(tree):
        dirs.sort()
        rel_top = os.path.relpath(top, tree).replace(os.sep, "/")
        for n in sorted(dirs + names):
            full = os.path.join(top, n)
            mode = os.lstat(full).st_mode
            if stat.S_ISLNK(mode):
                what = "l " + os.readlink(full).replace(os.sep, "/")
            elif stat.S_ISDIR(mode):
                what = "d %o" % stat.S_IMODE(mode)
            else:
                what = "f %o %s" % (stat.S_IMODE(mode), file_digest(full))
            h.update(("%s/%s\0%s\n" % (rel_top, n, what)).encode("utf-8", "surrogateescape"))
    return h.hexdigest()


def tree_size(tree: str) -> int:
    return sum(os.lstat(os.path.join(top, n)).st_size for top, _, names in os.walk(tree) for n in names)


def file_digest(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(MIB), b""):
            h.update(block)
    return h.hexdigest()


def verity_tree(path: str, blocks: int) -> Tuple[bytes, str]:
    """dm-verity's hash tree over the file's first BLOCKS blocks (type 1, SHA-256, no salt), the top level first, and
    its root digest."""
    level = bytearray()
    with open(path, "rb") as f:
        for _ in range(blocks):
            level += hashlib.sha256(f.read(BLOCK)).digest()
    levels = []
    while len(level) > 32:
        level += bytes(-len(level) % BLOCK)
        levels.append(bytes(level))
        above = bytearray()
        for at in range(0, len(level), BLOCK):
            above += hashlib.sha256(level[at:at + BLOCK]).digest()
        level = above
    return b"".join(reversed(levels)), bytes(level).hex()


class Packed(NamedTuple):
    path: str
    size: int
    sha256: str
    data_blocks: int
    root: str


def check_file(path: str, data_blocks: int) -> Packed:
    """The facts of a program's file; Refused when its hash tree is not that of its data."""
    size = os.path.getsize(path)
    hashes, root = verity_tree(path, data_blocks)
    with open(path, "rb") as f:
        f.seek(data_blocks * BLOCK)
        if size != data_blocks * BLOCK + len(hashes) or f.read() != hashes:
            raise Refused("%s: its hash tree does not fit its data" % path)
    return Packed(path, size, file_digest(path), data_blocks, root)


def classes_time(tree: str, folder: str) -> Optional[int]:
    """The time the class archives (CDS) in FOLDER, <app>/lib/classes, were made for; None when the release has none.
    Its made-for is "<seconds since 1970> </app>" (hakuX's dist/ready_classes.sh)."""
    where = native(tree, folder)
    if not os.path.isdir(where):
        return None
    app = "/" + folder.rsplit("/", 2)[0]
    try:
        with open(os.path.join(where, "made-for"), encoding="utf-8", newline="") as f:
            said = f.read(4096)
    except OSError:
        said = ""
    m = re.match(r"([1-9]\d{0,10}) (/.*)\n\Z", said, re.A)
    if not m or m.group(2) != app:
        raise Refused("%s/made-for says %r, not a time and %s" % (folder, said, app))
    return int(m.group(1))


def check_classes(tree: str, folder: str, when: int) -> None:
    """Refused when Java would not take a class archive in FOLDER with the files of TREE. Java 21 compares each jar's
    path, time and size and the size of lib/modules (SharedClassPathEntry in its filemap.hpp, where the time and the size
    lie side by side, a time of 0 for modules)."""
    app = folder.rsplit("/", 2)[0]
    jars = {n: "%s/lib/app/%s" % (app, n) for n in os.listdir(native(tree, app + "/lib/app")) if n.endswith(".jar")}
    archives = sorted(n for n in os.listdir(native(tree, folder)) if n.endswith(".jsa"))
    bad = [] if archives else ["%s has no archive" % folder]
    facts = [(app + "/runtime/lib/modules", 0)]
    for rel in sorted(jars.values()):
        time = int(os.stat(native(tree, rel)).st_mtime)
        if time != when:
            bad.append("%s has the time %d, the class archives want %d" % (rel, time, when))
        facts.append((rel, when))
    for n in archives:
        with open(native(tree, folder + "/" + n), "rb") as f:
            data = f.read()
        for rel, time in facts:
            size = os.path.getsize(native(tree, rel))
            if struct.pack("<qq", time, size) not in data:
                bad.append("%s was not made with a %s of %d bytes and the time %d" % (n, rel, size, time))
        named = re.findall(re.escape(("/%s/lib/app/" % app).encode()) + rb"([^/:\0]+\.jar)", data)
        gone = {b.decode("utf-8", "replace") for b in named} - set(jars)
        bad += ["%s wants %s, which is not there" % (n, j) for j in sorted(gone)]
    if bad:
        raise Refused("\n".join(bad))


def pack(program_id: str, tree: str, cache: str, classes: str = "") -> Packed:
    when = classes_time(tree, classes) if classes else None
    if classes:
        print("program_pack: %s: %s" % (program_id, "no class archives in its release, Java makes them on the device"
                                        if when is None else "class archives for the time %d" % when))
    options = [o % (PACK_TIME if when is None else when) if "%d" in o else o for o in PACK_OPTIONS]
    options.append("-U%s" % uuid.uuid5(uuid.NAMESPACE_URL, "thimsy:program:" + program_id))
    key = tree_digest(tree, options)
    image, facts = os.path.join(cache, key + ".img"), os.path.join(cache, key + ".json")
    try:
        with open(facts, encoding="utf-8") as f:
            was = json.load(f)
        have = check_file(image, was["data_blocks"])
        if (have.sha256, have.root) == (was["sha256"], was["root"]):
            return have
        print("program_pack: %s: its kept file is damaged and made again" % program_id, file=sys.stderr)
    except (OSError, ValueError, KeyError, Refused):
        pass
    new = image + ".new"
    for old in (new, image, facts):
        if os.path.lexists(old):
            os.remove(old)
    run = {} if when is None else {"env": {k: v for k, v in os.environ.items() if k != "SOURCE_DATE_EPOCH"}}
    subprocess.run(MKFS + options + [new, tree], check=True, stdout=subprocess.DEVNULL, **run)
    blocks = -(-os.path.getsize(new) // BLOCK)
    with open(new, "r+b") as f:
        f.truncate(blocks * BLOCK)
    hashes, root = verity_tree(new, blocks)
    with open(new, "ab") as f:
        f.write(hashes)
    back = image + ".tree"
    shutil.rmtree(back, ignore_errors=True)
    os.makedirs(back)
    subprocess.run(FSCK + ["--extract=" + back, "--overwrite", "--preserve-perms", new], check=True,
                   stdout=subprocess.DEVNULL)
    if tree_digest(back, options) != key:
        raise Refused("%s: read back, the packed file differs from what went in" % program_id)
    if when is not None:
        check_classes(back, classes, when)
    shutil.rmtree(back)
    done = check_file(new, blocks)
    if done.root != root:
        raise Refused("%s: its hash tree changed while it was written" % program_id)
    os.replace(new, image)
    with open(facts, "w", encoding="utf-8", newline="\n") as f:
        json.dump({"data_blocks": blocks, "root": root, "sha256": done.sha256}, f)
    return done._replace(path=image)


# -- split -----------------------------------------------------------------------------------

def version_of(package: str, build: Optional[str]) -> str:
    """The version in the name of the package's build folder, "" when it is not known. A tree that is built on keeps
    the folders of earlier versions: the one installed last counts."""
    if not package or not build or not os.path.isdir(build):
        return ""
    best = (-1.0, "")
    for n in sorted(os.listdir(build)):
        said = re.match(re.escape(package) + r"-(v?\d.*|[0-9a-f]{40})\Z", n)
        if not said:
            continue
        stamp = os.path.join(build, n, ".stamp_target_installed")
        when = os.path.getmtime(stamp) if os.path.exists(stamp) else 0.0
        best = max(best, (when, said.group(1)))
    return best[1][:10] if re.match(r"[0-9a-f]{40}\Z", best[1]) else best[1]


def definitions_programs(folder: str) -> List[str]:
    """Every program a definition starts on Linux."""
    out = set()
    for n in sorted(os.listdir(folder)):
        if n.endswith(".json"):
            with open(os.path.join(folder, n), encoding="utf-8") as f:
                out |= {e["argv"][0] for e in json.load(f).get("launch", {}).get("linux", [])}
    return sorted(out)


def fill(root: str, program: Program, tree: str, shared: Set[str]) -> None:
    """Moves the program's files into TREE. SHARED (libraries) are copied: another program may need them too."""
    for rel in sorted(program.files | set(program.libs)):
        src, dst = native(root, rel), native(tree, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.islink(src):
            os.symlink(os.readlink(src), dst)
        elif os.path.isdir(src):
            os.mkdir(dst)
        elif rel in shared or os.lstat(src).st_nlink > 1:
            shutil.copyfile(src, dst)
            shutil.copymode(src, dst)
        else:
            os.rename(src, dst)
    # As in bt_pack.py: whatever the build host's umask, and the launch's /usr takes the folders' modes from here.
    os.chmod(tree, 0o755)
    for top, dirs, _ in os.walk(tree):
        for d in dirs:
            if not os.path.islink(os.path.join(top, d)):
                os.chmod(os.path.join(top, d), 0o755)


def take_out(root: str, gone: Iterable[str]) -> None:
    """Removes what left, and the folders that only held it."""
    folders = set()
    for rel in gone:
        full = native(root, rel)
        if os.path.isdir(full) and not os.path.islink(full):
            os.rmdir(full)
        elif os.path.lexists(full):
            os.remove(full)
        folders.update(parents(rel))
    for d in sorted(folders, key=lambda x: (-x.count("/"), x)):
        full = native(root, d)
        if d.count("/") > 1 and os.path.isdir(full) and not os.path.islink(full) and not os.listdir(full):
            os.rmdir(full)


def write_text(path: str, text: str) -> None:
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    os.chmod(path, 0o644)


def split(root: str, table_path: str, definitions: str, also: List[str], build: Optional[str], cache: str,
          out: str) -> List[dict]:
    """Returns the list's programs."""
    table = read_table(table_path)
    programs, drop = choose(root, table)
    tree = Tree(root)
    result = split_libraries(tree, [Tree(a) for a in also], programs, drop, table.get("keep", []))
    problems = list(result.problems)
    owner = {"/" + f: p for p in programs for f in p.files}
    for start in definitions_programs(definitions):
        p = owner.get(start)
        if p is None:
            continue
        full = native(root, start.lstrip("/"))
        if os.name != "nt" and not os.path.islink(full) and not os.stat(full).st_mode & 0o111:
            problems.append("%s starts %s, which may not be run" % (p.id, start))
        p.provides = sorted(set(p.provides) | {start})
    if problems:
        raise Refused("\n".join(problems))

    for lib, users in sorted(result.moved.items()):
        if lib not in tree.links:
            print("program_pack: /%s goes with %s" % (lib, ", ".join(users)))
    several = [lib for lib, users in result.moved.items() if len(users) > 1 and lib not in tree.links]
    print("program_pack: %d libraries go, %d of them into more than one program"
          % (sum(1 for lib in result.moved if lib not in tree.links), len(several)))
    for lib in result.unneeded:
        print("program_pack: nothing needs /%s, which stays" % lib)

    shutil.rmtree(out, ignore_errors=True)
    trees = os.path.join(out, "trees")
    os.makedirs(trees)
    os.makedirs(cache, exist_ok=True)
    shared = set(result.moved)
    for p in programs:
        fill(root, p, os.path.join(trees, p.id), shared)
    take_out(root, sorted(drop | shared | {f for p in programs for f in p.files}))
    for d in table.get("folders", []):       # mount points
        os.makedirs(native(root, d), exist_ok=True)
        os.chmod(native(root, d), 0o755)

    by_id = {p.id: p for p in programs}
    for p in programs:
        beside = list(p.with_) + ([p.group] if p.kind == "core" else [])
        beside += [w for b in beside for w in by_id[b].with_]
        bad, _ = elf_deps.check(os.path.join(trees, p.id), root, native(root, LIB_DIR + "/libc.so.6"),
                                extra=[os.path.join(trees, b) for b in dict.fromkeys(beside) if b != p.id])
        problems += ["%s: %s" % (p.id, b) for b in bad]
    if problems:
        raise Refused("\n".join(problems))

    # mkfs.erofs uses one processor; the largest first, so that none is left alone at the end.
    order = sorted(programs, key=lambda p: -tree_size(os.path.join(trees, p.id)))
    with ThreadPoolExecutor(max_workers=min(8, os.cpu_count() or 1)) as pool:
        packed = dict(zip((p.id for p in order),
                          pool.map(lambda p: pack(p.id, os.path.join(trees, p.id), cache, p.classes), order)))
    entries = []
    used = set()
    for p in programs:
        done = packed[p.id]
        used.add(os.path.basename(done.path)[:-len(".img")])
        name = "%s-%s.img" % (p.id, done.sha256[:12])
        to = os.path.join(out, "opt", *p.folder.split("/"), name)
        os.makedirs(os.path.dirname(to), exist_ok=True)
        try:
            os.link(done.path, to)
        except OSError:
            shutil.copyfile(done.path, to)
        entries.append({"id": p.id, "kind": p.kind, "group": p.group, "name": p.name,
                        "version": version_of(p.package, build), "folder": p.folder, "file": name, "size": done.size,
                        "sha256": done.sha256, "data_blocks": done.data_blocks, "root": done.root,
                        "provides": sorted(p.provides), "with": p.with_})
        print("program_pack: %s, %d bytes" % (name, done.size))
    for n in os.listdir(cache):
        if n.split(".", 1)[0] not in used:
            full = os.path.join(cache, n)
            shutil.rmtree(full) if os.path.isdir(full) else os.remove(full)
    shutil.rmtree(trees)

    text = json.dumps({"format": FORMAT, "programs": entries}, indent=2, sort_keys=True, ensure_ascii=False) + "\n"
    sums = "".join("%s  %s/%s\n" % (e["sha256"], e["folder"], e["file"]) for e in entries)
    for base in (out, native(root, os.path.dirname(LIST))):
        write_text(os.path.join(base, os.path.basename(LIST)), text)
        write_text(os.path.join(base, os.path.basename(SUMS)), sums)
    print("program_pack: %d programs, %d bytes" % (len(entries), sum(e["size"] for e in entries)))
    return entries


# -- the bundle ------------------------------------------------------------------------------

def round_up(n: int, step: int) -> int:
    return -(-n // step) * step


class Digesting:
    """A file that is only written to, with the digest and the number of the bytes."""

    def __init__(self, f) -> None:
        self.f, self.sum, self.size = f, hashlib.sha256(), 0

    def write(self, data: bytes) -> int:
        self.sum.update(data)
        self.size += len(data)
        return self.f.write(data)


def bundle(opt: str, packins: str, games_start: int, image: str, conf: str, guard: str) -> Dict[str, int]:
    members: List[Tuple[str, str]] = [("Linux", opt)]
    copy = 0
    games = [(d, os.path.join(packins, d)) for d in ("ROMs", "ES-DE")]
    for name, top in [("Linux/opt", opt)] + [g for g in games if os.path.isdir(g[1])]:
        members.append((name, top))
        for d, dirs, names in os.walk(top):
            dirs.sort()
            rel = os.path.relpath(d, top).replace(os.sep, "/")
            for n in sorted(dirs + names):
                full = os.path.join(d, n)
                if os.path.islink(full) or not (os.path.isdir(full) or os.path.isfile(full)):
                    raise Refused("%s is a link or a device: exFAT has none" % full)
                members.append(("%s/%s" % (name, n if rel == "." else rel + "/" + n), full))
                copy += 0 if os.path.isdir(full) else round_up(os.path.getsize(full), CLUSTER)
    # os.walk gives a folder's own names before what is in its subfolders, so each folder comes before its content.
    with open(image, "wb") as f:
        f.write(bytes(MIB))
        out = Digesting(f)
        with tarfile.open(fileobj=out, mode="w|", format=tarfile.USTAR_FORMAT, encoding="utf-8") as tar:
            for name, full in members:
                info = tarfile.TarInfo(name)
                info.mtime = PACK_TIME
                if os.path.isdir(full):
                    info.type, info.mode = tarfile.DIRTYPE, 0o755
                    tar.addfile(info)
                else:
                    info.size, info.mode = os.path.getsize(full), 0o644
                    with open(full, "rb") as src:
                        tar.addfile(info, src)
        out.write(bytes(-out.size % MIB))
        size = MIB + out.size
        ident = out.sum.hexdigest()
        f.seek(0)
        f.write(gpt_check.bundle_header(ident))
    start_mib = round_up(games_start + TABLES_MIB + -(-copy // MIB) + SPARE_MIB, BUNDLE_STEP_MIB)
    facts = {"bundle.start": start_mib * MIB // 512, "bundle.size": size, "bundle.copy": copy, "bundle.id": ident}
    with open(guard, "wb") as f:
        f.write(gpt_check.guard_bytes(facts))
    write_text(conf, "".join("%s=%s\n" % (k, facts[k]) for k in facts))
    print("program_pack: bundle of %d files and folders, %d bytes, at %d MiB" % (len(members), size, start_mib))
    return facts


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd")
    s = sub.add_parser("split", help="take the programs out of a root and pack them")
    s.add_argument("--root", required=True, help="the unpacked root; it is changed")
    s.add_argument("--table", required=True, help="tools/programs.json")
    s.add_argument("--definitions", required=True, help="the emulator definitions")
    s.add_argument("--also", action="append", default=[], help="a tree of the system that is not in the root")
    s.add_argument("--tier-build", help="the tier tree's build folder, for the versions")
    s.add_argument("--cache", required=True, help="where packed files are kept between runs")
    s.add_argument("--out", required=True, help="emptied first")
    b = sub.add_parser("bundle", help="make a new card's bundle")
    b.add_argument("--opt", required=True, help="split's OUT/opt")
    b.add_argument("--packins", required=True, help="the folder with the free games' ROMs and ES-DE")
    b.add_argument("--games-start", required=True, type=int, metavar="MIB")
    b.add_argument("-o", "--out", required=True)
    b.add_argument("--conf", required=True)
    b.add_argument("--guard", required=True)
    args = ap.parse_args(argv)
    if args.cmd is None:
        ap.print_usage(sys.stderr)
        return 2
    try:
        if args.cmd == "split":
            split(args.root, args.table, args.definitions, args.also, args.tier_build, args.cache, args.out)
        else:
            bundle(args.opt, args.packins, args.games_start, args.out, args.conf, args.guard)
    except (Refused, subprocess.CalledProcessError) as e:
        for line in str(e).split("\n"):
            print("program_pack: %s" % line, file=sys.stderr)
        return 1
    except (OSError, ValueError, KeyError) as e:
        print("program_pack: %s: %s" % (type(e).__name__, e), file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
