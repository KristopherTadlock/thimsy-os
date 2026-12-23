#!/usr/bin/env python3
"""What two builds of nano-headless do from the press that starts a game to their end (AL-06): the launch keys
and their values in the order written, the launch, the display's end and the exit, for each way to start one.

  python3 -m tests.e2e.nano_launch_sites old=<nano-headless> new=<nano-headless> --features firmware|linux

Fails, after every way was tried, if the two differ, or if a way starts nothing. The ways it does not reach (the
DS player and the previews of Quick Resume on the firmware, which need the emulators themselves) are read by
tools/nano-tree/tests/test_launch_sites.py.
"""
from __future__ import annotations

import argparse
import difflib
import json
import os
import shutil
import sys
import tempfile
import time

from tests.e2e import nano_scenario

SNES = "/storage/1234-ABCD/ROMs/snes/"
RECENT = ("#nano-recent v2\n" + SNES + "First Game.sfc\tsnes9x_libretro_android.so\t\t\tFirst Game\tSNES\tsnes\n"
          "/storage/1234-ABCD/ROMs/psp/Disc.iso\t\torg.ppsspp.ppsspp\tfile\tDisc\tPSP\tpsp\n")
GAMES = {SNES + "First Game.sfc": "not a real ROM\n", SNES + "Second Game.sfc": "not a real ROM\n"}
DISC = {"/storage/1234-ABCD/ROMs/psp/Disc.iso": "not a real ROM\n"}
PACKAGES = {"/data/system/packages.list":
            "com.retroarch.aarch64 10100 0 /data/user/0/com.retroarch.aarch64 default 3003 0 1 1 @system\n"
            "org.example.app 10101 0 /data/user/0/org.example.app default 3003 0 1 1 @null\n"}
BROWSER = "org.example.browser|Browser|org.example.browser/.Main\n"
LEGACY = {"persist.gammaos.nano.ps3xmb": "0"}
BOTH, FIRMWARE, LINUX = ("firmware", "linux"), ("firmware",), ("linux",)

# name: (platforms, more of the boot step, what is pressed; "nav x" is Nano's own test hook). A way with nothing
# pressed starts its game at the boot.
WAYS = {
    "system list, a core": (BOTH, {"files": GAMES}, ["DPAD_DOWN", "A", "DPAD_DOWN", "A"]),
    "system list, an emulator's app": (BOTH, {"files": DISC}, ["DPAD_DOWN", "A", "A"]),
    "Recently Played, a core": (BOTH, {"files": dict(GAMES, **{"/data/system/nano_xmb_recent.list": RECENT})}, ["A", "A"]),
    "Recently Played, an emulator's app":
        (BOTH, {"files": dict(DISC, **{"/data/system/nano_xmb_recent.list": RECENT})}, ["A", "DPAD_DOWN", "A"]),
    "Minima": (BOTH, {"files": GAMES, "props": {"persist.gammaos.nano.ndstheme": "2"}},
               ["A", "DPAD_DOWN", "A", "DPAD_DOWN", "A"]),
    "an app": (BOTH, {"files": PACKAGES}, ["A", "A"]),
    "Android's settings": (FIRMWARE, {"props": {"ro.build.characteristics": "tv"}}, ["nav settings", "A"]),
    "the browser": (FIRMWARE, {"files": {"/data/system/nano_browsers.txt": BROWSER}}, ["DPAD_RIGHT", "A"]),
    "the browser Android names": (FIRMWARE, {"files": {"/data/system/nano_browsers.txt": BROWSER + BROWSER.replace("browser", "other")}},
                                  ["DPAD_RIGHT", "A"]),
    "the old menu, RetroArch": (FIRMWARE, {"props": LEGACY}, ["nav enter"]),
    "the old menu, an app": (FIRMWARE, {"props": LEGACY, "files": PACKAGES}, ["nav down", "nav down", "nav enter", "nav enter"]),
    "Quick Resume": (LINUX, {"quick_resume": "linux", "files": dict(GAMES, **{
        "/data/system/nano_qr_rom.txt": SNES + "First Game.sfc"}), "props": {
            "persist.gammaos.nano.qr_prepared": "1", "persist.gammaos.nano.qr_rom": SNES + "First Game.sfc",
            "persist.gammaos.nano.qr_core": "/data/data/com.retroarch.aarch64/cores/snes9x_libretro_android.so",
            "persist.thimsy.qr.closed": "graceful"}}, []),
}
# The keys of a launch and of the way back. The other properties are Nano's own threads', which write them at
# any time.
KEYS = ("sys.gammaos.nano.launch", "sys.gammaos.nano.do_launch", "sys.gammaos.nano.handoff_fired",
        "sys.gammaos.nano.pending_exit", "sys.gammaos.nano.drop_", "sys.gammaos.nano.return_",
        "sys.gammaos.nano.nds_return", "sys.gammaos.nano.esde_return", "sys.gammaos.nano.xmb_return",
        "sys.gammaos.nano.menu_active", "sys.gammaos.nano.app_launched", "sys.gammaos.nano.cache_",
        "sys.gammaos.nano.drm_active", "persist.gammaos.nano.qr_", "service.bootanim.", "sys.gammaos.drastic_nano.",
        "sys.thimsy.launch.", "sys.gammaos.gamepad.session")
TIMES = ("sys.gammaos.nano.drop_fence_ns", "sys.gammaos.nano.launch_time")


def told(run, since):
    """What Nano did from the event `since` on, a line each. The host reports a write once or twice (as it is
    made, and as it is seen in the store), so only a write that changes a key's value has a line."""
    out, now = [], {}
    for e in run.events.all[since:]:
        kind = e.get("ev")
        if kind == "prop" and str(e.get("key", "")).startswith(KEYS):
            key, value = e["key"], "<time>" if e["key"] in TIMES else e.get("value", "")
            if now.get(key) != value:
                out.append("%s=%s" % (key, value))
            now[key] = value
        elif kind in ("launch", "drm_stop", "exit"):
            out.append(kind + " " + json.dumps({k: v for k, v in sorted(e.items()) if k not in ("ev", "t_ms", "presents")}))
    return out


def play(binary, more, keys, work):
    boot = {"boot": dict(more, shell={"unexpected": "allow"}, emulators={
        "cores": ["snes9x_libretro_android.so"], "apps": ["org.ppsspp.ppsspp"],
        "defaults": [{"system": "snes", "core": "snes9x_libretro_android.so", "package": "", "intent": ""},
                     {"system": "psp", "core": "", "package": "org.ppsspp.ppsspp", "intent": ""}]},
        props=dict({"persist.gammaos.nano.theme": "xmb", "persist.gammaos.nano.grab_input": "1",
                    "sys.boot_completed": "1"}, **more.get("props", {})))}
    run = nano_scenario.HeadlessRun(binary, nano_scenario.parse(json.dumps(boot), "site"), work,
                                    assets=os.environ.get("THIMSY_NANO_ASSETS") or None)
    run.prepare()
    try:
        run.start()
        since = 0
        if keys:
            run.wait_for(lambda: run.presents() >= 5, 60000, "the first frames")
            time.sleep(3)
            for i, key in enumerate(keys):
                if i == len(keys) - 1 or key == "nav settings":
                    run.events.poll()
                    since = since or len(run.events.all)
                if key.startswith("nav "):
                    run.layout.write_props({"sys.gammaos.nano.nav": key[4:]})
                else:
                    run.press(nano_scenario.key_code(key), 80, None)
                time.sleep(1)
        run.wait_for(lambda: any(e.get("ev") == "launch" for e in run.events.all[since:]), 30000, "a launch")
        run.quit_sent = True   # it ends by itself
        run.wait_for(lambda: not run.running(), 30000, "Nano's end after the launch")
        run.check_exits()
        run.events.poll()
        files = []
        for name in ("nano_launch_rom.txt", "nano_launch_intent.txt", "nano_xmb_recent.list"):
            try:
                with open(run.layout.resolve("/data/system/" + name), encoding="utf-8") as f:
                    files.append("%s: %r" % (name, f.read()))
            except FileNotFoundError:
                files.append(name + ": none")
        return told(run, since) + files
    except nano_scenario.ScenarioFailure as e:
        raise nano_scenario.ScenarioFailure("%s\n%s" % (e, run.context()))
    finally:
        run.stop()


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("builds", nargs=2, metavar="name=binary")
    ap.add_argument("--features", choices=BOTH, required=True)
    args = ap.parse_args(argv)
    builds = [b.split("=", 1) for b in args.builds]
    work = tempfile.mkdtemp(prefix="nano-sites-")
    wrong = []
    try:
        for n, (way, (platforms, more, keys)) in enumerate(WAYS.items()):
            if args.features not in platforms:
                continue
            got = []
            for name, binary in builds:
                try:
                    got.append(play(binary, more, keys, os.path.join(work, "%d-%s" % (n, name))))
                except nano_scenario.ScenarioFailure as e:
                    print("== %s, %s: %s" % (way, name, e), flush=True)
            if len(got) < 2:
                wrong.append(way + ": does not start or does not end")
                continue
            same = got[0] == got[1]
            print("== %s: %s, %d steps" % (way, "the same" if same else "DIFFERENT", len(got[1])), flush=True)
            print("\n".join("     " + x for x in got[1]) if same else
                  "\n".join(difflib.unified_diff(got[0], got[1], builds[0][0], builds[1][0], lineterm="")), flush=True)
            if not same:
                wrong.append(way + ": different")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    if wrong:
        print("\n" + "\n".join(wrong), file=sys.stderr)
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
