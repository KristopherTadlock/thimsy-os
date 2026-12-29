#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""make-seed.py PYLIBS.ZIP PORTS.JSON MULTIVERSE.JSON GAME.ZIP GAME.GPTK OUT: what PortMaster would fetch or ask
at its first start, made at build time (CU-PM-READY-1, -3). OUT/config has its settings, its two lists of ports
and its runtimes; OUT/ports has the game that is installed on a new device.

The release's own code turns the pinned ports.json files into the lists it keeps on the card, so their form is
always the one it reads. It gets no network: `requests` is replaced by a stand-in (the build's Python has no TLS
anyway), and the one download update() makes is answered from the pinned file. The build stops when a list comes
out empty or the game's archive is not laid out as expected.
"""
import hashlib
import importlib
import json
import os
import sys
import tempfile
import types
import zipfile
from pathlib import Path

# "Checked" for good: harbourmaster loads a list again, with 100 MB of pictures, before its menu shows once this
# is over an hour ago, and a date to come never is. seed.py knows the same date.
NEVER = "2099-01-01T00:00:00"
LISTS = {"pm": "020_portmaster.source.json", "pmmv": "021_portmaster.multiverse.source.json"}
CONFIG = {"disclaimer": True, "first-run": False, "last-info-check": NEVER, "theme": "default_theme", "version": 2}

GAME_SCRIPT = "Mr. Rescue.sh"
GAME_FOLDER = "mrrescue"
GAME_NEEDS = ("mrrescue.love", "mrrescue.gptk", "gameinfo.xml", "cover.png", "port.json",
              "licenses/LICENSE.mrrescue.txt", "licenses/LICENSE.love2d.txt")


def fail(text: str) -> None:
    sys.exit("make-seed.py: " + text)


def load_release(pylibs: Path, work: Path):
    """The release's harbourmaster package, working in the folder WORK."""
    with zipfile.ZipFile(pylibs) as z:
        z.extractall(work / "code")
    for name in ("home", "tools", "tmp"):
        (work / name).mkdir()
    os.environ.update(HOME=str(work / "home"), XDG_DATA_HOME=str(work / "home"), HM_TOOLS_DIR=str(work / "tools"),
                      HM_PORTS_DIR=str(work / "tools"), HM_SCRIPTS_DIR=str(work / "tools"))
    os.chdir(work / "tmp")   # it looks for a .git beside the current folder
    offline = types.ModuleType("requests")
    offline.exceptions = types.SimpleNamespace(RequestException=OSError, ConnectionError=OSError)

    def get(url, *_args, **_kw):
        fail("the release's code asked for %s" % url)
    offline.get = get
    sys.modules["requests"] = offline
    sys.path[:0] = [str(work / "code" / "exlibs"), str(work / "code" / "pylibs")]
    importlib.import_module("loguru").logger.remove()
    return importlib.import_module("harbourmaster")


def make_config(pylibs: Path, lists: dict, out: Path, work: Path) -> None:
    harbourmaster = load_release(pylibs, work)
    source = importlib.import_module("harbourmaster.source")
    hm = harbourmaster.HarbourMaster({"offline": True, "quiet": True}, tools_dir=work / "tools",
                                     ports_dir=work / "tools", scripts_dir=work / "tools", temp_dir=work / "tmp")
    kept = work / "tools" / "PortMaster" / "config"
    out.mkdir(parents=True)
    for prefix, name in LISTS.items():
        with open(lists[prefix], encoding="utf-8") as f:
            pinned = json.load(f)
        src = hm.sources[prefix]
        source.fetch_json = lambda _url, data=pinned: data
        src._update = lambda: None   # images.zip
        src.update()
        with open(kept / name, encoding="utf-8") as f:
            made = json.load(f)
        ports = made["data"].get("ports") or []
        if len(ports) != len(pinned["ports"]) or not ports:
            fail("%s has %d ports, %s has %d" % (lists[prefix], len(pinned["ports"]), name, len(ports)))
        # The day of the newest port, for seed.py: a later image's list replaces an older one.
        dates = [str((info.get("source") or {}).get("date_updated") or "") for info in made["data"]["info"].values()]
        if not max(dates):
            fail("%s has no dates" % lists[prefix])
        made["last_checked"] = NEVER
        made = {"thimsy-list": max(dates), **made}   # first: seed.py reads only the file's first bytes
        write_json(out / name, made)
        print("make-seed.py: %s: %d ports, newest of %s" % (name, len(ports), made["thimsy-list"]))
    with open(kept / "runtimes.json", encoding="utf-8") as f:
        runtimes = json.load(f)
    if not runtimes:
        fail("no runtimes in %s" % lists["pm"])
    for runtime in runtimes.values():
        runtime.pop("local", None)   # what the device has: PortMaster looks for itself
    write_json(out / "runtimes.json", runtimes)
    write_json(out / "config.json", CONFIG)


def write_json(path: Path, data) -> None:
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(data, f, separators=(",", ":"))


def make_game(archive: Path, gptk: Path, out: Path) -> None:
    """The port as PortMaster leaves it installed, with Thimsy's button file."""
    out.mkdir(parents=True)
    with zipfile.ZipFile(archive) as z:
        for info in z.infolist():
            parts = info.filename.rstrip("/").split("/")
            if parts[0] not in (GAME_SCRIPT, GAME_FOLDER) or ".." in parts:
                fail("%s has an unexpected %s" % (archive.name, info.filename))
        z.extractall(out)
    folder = out / GAME_FOLDER
    for name in [folder / n for n in GAME_NEEDS] + [out / GAME_SCRIPT]:
        if not name.is_file() or not name.stat().st_size:
            fail("%s has no %s" % (archive.name, name.relative_to(out)))
    (folder / "mrrescue.gptk").write_bytes(gptk.read_bytes())
    with open(folder / "port.json", encoding="utf-8") as f:
        port = json.load(f)
    md5 = hashlib.md5(archive.read_bytes()).hexdigest()   # by it PortMaster knows a newer one
    port["status"] = {"source": "PortMaster", "md5": md5, "status": "Installed"}
    with open(folder / "port.json", "w", encoding="utf-8", newline="\n") as f:
        json.dump(port, f, indent=4)
    for path in [out, *out.rglob("*")]:
        path.chmod(0o755 if path.is_dir() or path.suffix == ".sh" else 0o644)


def main(argv: list) -> int:
    pylibs, ports, multiverse, archive, gptk, out = (Path(a).resolve() for a in argv)
    with tempfile.TemporaryDirectory() as tmp:
        make_config(pylibs, {"pm": ports, "pmmv": multiverse}, out / "config", Path(tmp))
        os.chdir("/")
    make_game(archive, gptk, out / "ports")
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 7:
        sys.exit("usage: make-seed.py PYLIBS.ZIP PORTS.JSON MULTIVERSE.JSON GAME.ZIP GAME.GPTK OUT")
    sys.exit(main(sys.argv[1:]))
