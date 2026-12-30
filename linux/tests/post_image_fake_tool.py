# SPDX-License-Identifier: MIT
"""Fake build tools for test_post_image.py: fsck.erofs, mkfs.erofs,
mkfs.ext4, genimage, bmaptool, and stand-ins for tools/fit.py and tools/gpt_check.py.

    post_image_fake_tool.py NAME ARGS...

Each call appends one JSON line {"tool", "argv", "env"} to $FAKE_LOG and
writes small files shaped like the real outputs, so the scripts under test
can be followed end to end without Buildroot:

  * a fake EROFS image is 1024 zero bytes, the EROFS magic, then JSON
    {"files": {path: text}, "links": {path: target}, "modes": {path: "755"}}
    ("" is the root folder; every folder has a mode, so an empty one is seen
    too); mkfs.erofs writes one from a directory and fsck.erofs --extract
    unpacks one, folders' modes over the ones there as the real one does (it
    refuses to overwrite without --overwrite, as the real one does); mkfs.erofs
    -T's time, or SOURCE_DATE_EPOCH as 1.8.10 has it, is kept as "time" and every file unpacked gets it;
  * mkfs.ext4 -d writes the same JSON with the size, and checks that argument;
  * genimage checks every file its --config names is in --inputpath and
    writes the image the cfg names: JSON of the inputs' sizes and digests,
    or, with FAKE_GENIMAGE_GPT=good|basic, a real GPT image in the E.6
    layout shrunk (test_gpt_check.write_image), the idbloader input at
    sector 64, the cfg's disk-uuid and partition-uuid values, info at the
    cfg's size (64 MiB on RK3566) with the start of info.vfat at its place,
    and the 1 MiB tail after it; "basic" adds a second Microsoft basic data
    entry (a vold breach); a cfg with a bundle (linux/docs/programs.md 2) gets the
    guard where games will be, the bundle at the cfg's place and the tail after it;
  * bmaptool create writes the image's digest as its map;
  * fit.py build writes cards/<id>/fit/boot.img with the THIMSFIT header;
  * gpt_check.py fails for the device $FAKE_GPT_BAD names.

FAKE_FAIL=NAME makes that tool exit 1; FAKE_EROFS_BYTES pads mkfs.erofs's
output to that size (sparse).
"""
from __future__ import annotations

import hashlib
import json
import os
import re
import stat
import struct
import sys
from typing import Dict, List, Optional

Tree = Dict[str, Dict[str, str]]
EROFS_MAGIC = struct.pack("<I", 0xE0F5E1E2)
HERE = os.path.dirname(os.path.abspath(__file__))


def log(name: str, argv: List[str]) -> None:
    path = os.environ.get("FAKE_LOG")
    if not path:
        return
    env = {k: os.environ[k] for k in ("E2FSPROGS_FAKE_TIME", "SOURCE_DATE_EPOCH")
           if k in os.environ}
    with open(path, "a", encoding="utf-8") as f:
        f.write(json.dumps({"tool": name, "argv": argv, "env": env}) + "\n")


def native(p: str) -> str:
    """A path from Git Bash (/c/x) as Windows sees it (C:/x); others unchanged."""
    if os.name == "nt":
        m = re.match(r"^/([a-zA-Z])(/.*)?$", p)
        if m:
            return "%s:%s" % (m.group(1).upper(), m.group(2) or "/")
    return p


def tree(src: str) -> Tree:
    files: Dict[str, str] = {}
    links: Dict[str, str] = {}
    modes: Dict[str, str] = {}
    for dirpath, dirnames, filenames in os.walk(src):
        for full in [dirpath] + [os.path.join(dirpath, n) for n in dirnames + filenames]:
            rel = os.path.relpath(full, src).replace(os.sep, "/")
            rel = "" if rel == "." else rel
            if os.path.islink(full):
                links[rel] = os.readlink(full)
                continue
            modes[rel] = "%o" % stat.S_IMODE(os.lstat(full).st_mode)
            if os.path.isfile(full):
                with open(full, "rb") as f:
                    files[rel] = f.read().decode("utf-8", "surrogateescape")
    return {"files": files, "links": links, "modes": modes}


def write_fake_erofs(path: str, files: Dict[str, str], links: Optional[Dict[str, str]] = None,
                     modes: Optional[Dict[str, str]] = None, time: Optional[int] = None) -> None:
    content = {"files": files, "links": links or {}, "modes": modes or {}, "time": time}
    with open(path, "wb") as f:
        f.write(b"\0" * 1024 + EROFS_MAGIC + json.dumps(content, sort_keys=True).encode())
        f.write(b"\0" * (-f.tell() % 4096))   # whole blocks, as mkfs.erofs writes them


def read_fake_erofs(path: str) -> Tree:
    with open(path, "rb") as f:
        data = f.read()
    if data[1024:1028] != EROFS_MAGIC:
        raise SystemExit("fsck.erofs: %s: not an EROFS image" % path)
    return json.loads(data[1028:].split(b"\0", 1)[0].decode())


def mkfs_erofs(args: List[str], env: Optional[Dict[str, str]] = None) -> int:
    pos = [a for a in args if not a.startswith("-")]
    if len(pos) != 2:
        print("mkfs.erofs: want OUT SRC, got %r" % pos, file=sys.stderr)
        return 2
    out, src = native(pos[0]), native(pos[1])
    times = [a[2:] for a in args if a.startswith("-T")] + [(os.environ if env is None else env).get("SOURCE_DATE_EPOCH")]
    write_fake_erofs(out, time=next((int(t) for t in reversed(times) if t), None), **tree(src))
    pad = os.environ.get("FAKE_EROFS_BYTES")
    if pad and os.path.basename(out) == "rootfs.erofs":   # not the start system's
        with open(out, "r+b") as f:
            f.truncate(int(pad))
    return 0


def fsck_erofs(args: List[str]) -> int:
    dest = None
    overwrite = False
    image = None
    for a in args:
        if a.startswith("--extract="):
            dest = native(a.split("=", 1)[1])
        elif a == "--overwrite":
            overwrite = True
        elif not a.startswith("-"):
            image = native(a)
    if not dest or not image:
        print("fsck.erofs: want --extract=DIR IMAGE", file=sys.stderr)
        return 2
    content = read_fake_erofs(image)
    files, links = content["files"], content["links"]
    for rel in content["modes"]:
        if rel not in files:
            os.makedirs(os.path.join(dest, rel), exist_ok=True)
    for rel in list(files) + list(links):
        p = os.path.join(dest, rel)
        if os.path.lexists(p):
            if not overwrite:
                print("fsck.erofs: %s exists" % p, file=sys.stderr)
                return 1
            os.remove(p)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        if rel in links:
            os.symlink(links[rel], p)
        else:
            with open(p, "wb") as f:
                f.write(files[rel].encode("utf-8", "surrogateescape"))
            if content.get("time") is not None:
                os.utime(p, (content["time"], content["time"]))
    if os.name != "nt":  # Windows has no modes but a read-only flag, which would stop the next step
        for rel, mode in content["modes"].items():
            os.chmod(os.path.join(dest, rel), int(mode, 8))
    return 0


def mkfs_ext4(args: List[str]) -> int:
    src = None
    pos: List[str] = []
    i = 0
    with_value = {"-L", "-U", "-m", "-E", "-d", "-T", "-O", "-N", "-b"}
    while i < len(args):
        a = args[i]
        if a in with_value:
            if a == "-d":
                src = native(args[i + 1])
            i += 2
            continue
        if not a.startswith("-"):
            pos.append(a)
        i += 1
    if src is None or len(pos) != 2 or not re.match(r"^\d+k$", pos[1]):
        print("mkfs.ext4: want -d DIR OUT SIZEk, got %r" % args, file=sys.stderr)
        return 2
    with open(native(pos[0]), "w", encoding="utf-8") as f:
        json.dump(dict(tree(src), size=pos[1]), f, sort_keys=True)
    return 0


def cfg_images(cfg: str) -> List[str]:
    with open(cfg, encoding="utf-8") as f:
        return re.findall(r'^\s*image\s*=\s*"([^"]+)"', f.read(), re.M)


def cfg_output(cfg: str) -> str:
    with open(cfg, encoding="utf-8") as f:
        m = re.search(r"^image\s+(\S+)\s*\{", f.read(), re.M)
    assert m
    return m.group(1)


def genimage(args: List[str]) -> int:
    opts: Dict[str, str] = {}
    i = 0
    while i < len(args):
        opts[args[i]] = native(args[i + 1])
        i += 2
    need = ["--rootpath", "--tmppath", "--inputpath", "--outputpath", "--config"]
    for k in need:
        if k not in opts:
            print("genimage: %s missing" % k, file=sys.stderr)
            return 2
    for k in need[:4]:
        if not os.path.isdir(opts[k]):
            print("genimage: %s %s is not a directory" % (k, opts[k]), file=sys.stderr)
            return 2
    inputs = {}
    for name in cfg_images(opts["--config"]):
        p = os.path.join(opts["--inputpath"], name)
        if not os.path.isfile(p):
            print("genimage: %s not in the input path" % name, file=sys.stderr)
            return 1
        with open(p, "rb") as f:
            data = f.read()
        inputs[name] = {"size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
    out = os.path.join(opts["--outputpath"], cfg_output(opts["--config"]))
    mode = os.environ.get("FAKE_GENIMAGE_GPT")
    if mode:
        sys.path.insert(0, HERE)
        import test_gpt_check as g  # the test's own GPT writer
        sys.path.insert(0, os.path.join(os.path.dirname(HERE), "tools"))
        import gpt_check
        # The cfg's info size (64 MiB on RK3566, 1 MiB on QEMU) right behind the shrunk
        # layout's data, and the image's 1 MiB tail after it.
        with open(opts["--config"], encoding="utf-8") as f:
            images, _ = gpt_check.genimage_layout(f.read())
        im = images[0]
        info_s = next(e["size"] for e in im["partitions"] if e["name"] == "info") // 512
        parts = list(g.GOOD)
        parts[4] = ("info", g.BASIC, g.DATA_END, info_s)
        end = g.DATA_END + info_s
        if mode == "basic":
            parts.append(("games", g.BASIC, end, g.MIB_S // 2))
        idb = b""
        p = os.path.join(opts["--inputpath"], "idbloader.img")
        if os.path.isfile(p):
            with open(p, "rb") as f:
                idb = f.read()
        # The cfg's GUIDs (30-genimage.sh pins them, OA-9) and info's FAT (OA-2).
        guids = {e["name"]: e["uuid"] for e in im["partitions"] if e["uuid"]}
        disk = im["hdimage"].get("disk-uuid") or g.DISK
        fs = {}
        p = os.path.join(opts["--inputpath"], "info.vfat")
        if os.path.isfile(p):
            with open(p, "rb") as f:
                fs[g.DATA_END] = f.read(4096)
        for e in im["partitions"]:
            if e["name"] in ("guard", "bundle"):
                with open(os.path.join(opts["--inputpath"], e["name"] + ".img"), "rb") as f:
                    data = f.read()
                at = parts[4][2] + info_s + 2 * g.MIB_S if e["name"] == "guard" else e["offset"] // 512
                fs[at] = data
                end = max(end, at + len(data) // 512) if e["name"] == "bundle" else end
        g.write_image(out, parts, end + g.MIB_S, idbloader=idb, fs=fs, guids=guids, disk=disk)
    else:
        # As long as a card's first 8 MiB, where the update record goes (card_inputs reads the text).
        with open(out, "wb") as raw:
            raw.write(json.dumps({"inputs": inputs}, sort_keys=True).encode())
            raw.truncate(8 << 20)
    return 0


def card_inputs(path: str) -> Dict[str, Dict[str, object]]:
    """What the fake genimage took for a card."""
    with open(path, "rb") as f:
        return json.loads(f.read(1 << 20).split(b"\0", 1)[0].decode())["inputs"]


def bmaptool(args: List[str]) -> int:
    if len(args) != 4 or args[:2] != ["create", "-o"]:
        print("bmaptool: want create -o MAP IMAGE, got %r" % args, file=sys.stderr)
        return 2
    digest = hashlib.sha256()
    with open(native(args[3]), "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            digest.update(block)
    with open(native(args[2]), "w", encoding="utf-8") as f:
        f.write(digest.hexdigest())
    return 0


def fit_py(args: List[str]) -> int:
    if not args or args[0] != "build":
        return 2
    out = None
    for i, a in enumerate(args):
        if a == "--out-dir":
            out = native(args[i + 1])
    if out is None:
        return 2
    os.makedirs(out, exist_ok=True)
    body = (" ".join(args)).encode()
    sectors = (len(body) + 511) // 512
    with open(os.path.join(out, "boot.img"), "wb") as f:
        f.write((b"THIMSFIT" + struct.pack("<IIH", sectors, 1, 0)).ljust(512, b"\0") + body)
    return 0


def main(argv: List[str]) -> int:
    name, args = argv[0], argv[1:]
    log(name, args)
    if os.environ.get("FAKE_FAIL") == name:
        return 1
    if name == "mkfs.erofs":
        return mkfs_erofs(args)
    if name == "fsck.erofs":
        return fsck_erofs(args)
    if name == "mkfs.ext4":
        return mkfs_ext4(args)
    if name == "genimage":
        return genimage(args)
    if name == "bmaptool":
        return bmaptool(args)
    if name == "fit.py":
        return fit_py(args)
    if name == "gpt_check.py":
        return int(args[args.index("--device") + 1] == os.environ.get("FAKE_GPT_BAD"))
    print("fake tool: unknown %s" % name, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
