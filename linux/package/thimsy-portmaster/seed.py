#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""PortMaster ready from its first start (CU-PM-READY-1 to -4). The seed is what make-seed.py made at build time.

seed.py config SEED CONTROL     (start, before PortMaster) puts PortMaster's settings and its lists of ports in
    CONTROL/config, so that it opens in its menu with nothing to accept or to wait for. What is missing is added;
    a setting that is there stays. A list goes in where there is none, an empty one, or an older one than the
    image's. PortMaster then loads its lists anew only when the user asks for it in its Options.

seed.py lists SEED CONTROL      (run-port --prepare, before PortMaster was ever opened) the lists alone: they are
    megabytes, and the settings start with the time of PortMaster's first start.

seed.py game SEED PORTS ESDE    (D61ports) installs the game in SEED in the folder PORTS, once: PORTS then has
    .thimsy-game, and a game the user removes stays away. Nothing that is there is replaced. Its cover goes to
    ESDE, the ES-DE folder Nano takes pictures from ("" for none).
    Run as root it works as nano, whose folders those are. Exit 3: too little room, to be tried again.
"""
import json
import os
import re
import shutil
import subprocess
import sys
from datetime import datetime
from pathlib import Path

NEVER = "2099-01-01T00:00:00"   # make-seed.py has the same, and why
NANO = 1000
LEAVE_FREE = 64 << 20           # on the file system of the ports, for settings and saves
STAMP = ".thimsy-game"
PART = ".thimsy-game.part"      # the copy until all of it is there
WHOLE = ".whole"                # in PART: the copy is complete and on the card


def read_json(path: Path):
    """None: no such file. ValueError: not an object of JSON."""
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
    except FileNotFoundError:
        return None
    if not isinstance(data, dict):
        raise ValueError("not an object")
    return data


def write(path: Path, text: str) -> None:
    """Whole or not at all, also after a power cut."""
    tmp = path.with_name(".%s.thimsy" % path.name)
    try:
        with open(tmp, "w", encoding="utf-8") as f:
            f.write(text)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    finally:
        tmp.unlink(missing_ok=True)


def seed_settings(seed: Path, path: Path) -> None:
    ours = read_json(seed)
    now = read_json(path)
    if now is None:
        # PortMaster asks for its own newer release at most once an hour, and not at this first start.
        now = {"update_checked": datetime.now().isoformat()}
    want = {**ours, **now}
    want["last-info-check"] = ours["last-info-check"]
    want["first-run"] = False   # true: PortMaster empties the lists and loads them
    if want != now:
        write(path, json.dumps(want, indent=4, sort_keys=True))


def list_day(path: Path) -> str:
    """The day of a list as make-seed.py and seed_list write it, "" for any other: from its first bytes, so that
    the usual start does not have to read 4 MB of JSON."""
    try:
        with open(path, "rb") as f:
            m = re.match(rb'\{"thimsy-list":"([-0-9]+)",', f.read(64))
    except FileNotFoundError:
        return ""
    return m.group(1).decode() if m else ""


def seed_list(seed: Path, path: Path) -> bool:
    """True when the image's list went in."""
    ours = list_day(seed)
    if list_day(path) >= ours:
        return False
    try:
        now = read_json(path)
    except ValueError:
        now = None              # cut: PortMaster would leave the whole list out
    if now is not None and (now.get("data") or {}).get("ports"):
        # Loaded by PortMaster itself, on that day; an earlier image's list has its own day.
        checked = str(now.get("last_checked") or "")
        had = str(now.pop("thimsy-list", ""))
        day = had if checked == NEVER else checked[:10]
        if day >= ours:
            now["last_checked"] = NEVER
            write(path, json.dumps({"thimsy-list": day, **now}, separators=(",", ":")))
            return False
    write(path, seed.read_text(encoding="utf-8"))
    return True


def seed_runtimes(seed: Path, path: Path, new_lists: bool) -> None:
    try:
        now = read_json(path) or {}
    except ValueError:
        now = {}
    want = dict(now)
    for name, ours in read_json(seed).items():
        if name not in want:
            want[name] = ours
        elif new_lists:
            want[name] = {**want[name], "remote": ours["remote"]}
    if want != now:
        write(path, json.dumps(want, indent=4, sort_keys=True))


def config(seed: Path, control: Path, settings: bool = True) -> int:
    theirs = control / "config"
    theirs.mkdir(exist_ok=True)
    rc = 0
    steps = [lambda: seed_settings(seed / "config.json", theirs / "config.json")] if settings else []
    new = []
    for name in sorted(p.name for p in seed.glob("*.source.json")):
        steps.append(lambda name=name: new.append(seed_list(seed / name, theirs / name)))
    steps.append(lambda: seed_runtimes(seed / "runtimes.json", theirs / "runtimes.json", any(new)))
    for step in steps:
        try:
            step()
        except Exception as e:   # a full card, a settings file PortMaster cannot read, a list in a newer form
            print("seed.py: %s" % e, file=sys.stderr)
            rc = 1
    return rc


def add_cover(seed: Path, esde: str) -> None:
    media = Path(esde, "downloaded_media")
    if not esde or not media.is_dir():
        return
    covers = media / "ports" / "covers"
    for script in seed.glob("*.sh"):
        for cover in seed.glob("*/cover.png"):
            if not any(covers.glob(script.stem + ".*")):
                covers.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(cover, covers / (script.stem + ".png"))


def game(seed: Path, ports: Path, esde: str) -> int:
    if not os.environ.get("THIMSY_PORTS_SETUP"):   # the setup wizard waits for it, and no game runs
        os.nice(19)   # D61ports has it give way to a game (thimsy-readahead --run -), where the image has that
    if os.geteuid() == 0:
        os.setgroups([])
        os.setgid(NANO)
        os.setuid(NANO)
    os.umask(0o022)
    stamp, part = ports / STAMP, ports / PART
    if stamp.exists():
        shutil.rmtree(part, ignore_errors=True)   # cut in the last step below
        return 0
    # Folders first: a port is in the playlist when its script is.
    names = sorted((p.name for p in seed.iterdir()), key=lambda n: (not (seed / n).is_dir(), n))
    if not (part / WHOLE).exists():
        if part.exists():
            shutil.rmtree(part)
        if any(os.path.lexists(ports / n) for n in names):
            stamp.touch()       # the user's own copy
            return 0
        size = sum(p.stat().st_size for p in seed.rglob("*") if p.is_file())
        fs = os.statvfs(ports)
        if fs.f_bavail * fs.f_frsize < size + LEAVE_FREE:
            print("seed.py: too little room in %s" % ports, file=sys.stderr)
            return 3
        try:
            shutil.copytree(seed, part)
        except OSError:
            shutil.rmtree(part, ignore_errors=True)
            raise
        os.sync()
        (part / WHOLE).touch()
    for name in names:
        if (part / name).exists() and not os.path.lexists(ports / name):
            os.rename(part / name, ports / name)
    if not all(os.path.lexists(ports / n) for n in names):
        # PortMaster was opened meanwhile and the folder has moved into the card's image.
        print("seed.py: %s changed during the copy" % ports, file=sys.stderr)
        return 3
    stamp.touch()
    shutil.rmtree(part)
    # Its title and text in the playlist, as start does it for every port.
    merge = Path(__file__).resolve().parent / "gamelist-merge.py"
    subprocess.run([sys.executable, "-I", str(merge), str(ports)], check=False)
    try:
        add_cover(seed, esde)
    except OSError as e:
        print("seed.py: no cover: %s" % e, file=sys.stderr)
    os.sync()
    return 0


def main(argv: list) -> int:
    if len(argv) == 3 and argv[0] in ("config", "lists"):
        return config(Path(argv[1]), Path(argv[2]), settings=argv[0] == "config")
    if len(argv) == 4 and argv[0] == "game":
        return game(Path(argv[1]), Path(argv[2]), argv[3])
    sys.exit("usage: seed.py config|lists SEED CONTROL | seed.py game SEED PORTS ESDE")


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except OSError as e:
        sys.exit("seed.py: %s" % e)
