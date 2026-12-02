#!/usr/bin/env python3
"""Turns on libretro MAME's per-game button profiles in a core options file (decision D1,
arcade_controls_plan.md §6.3).

usage: mame_opt.py MAME_OPT

MAME_OPT is RetroArch's MAME/MAME.opt in the payload tree (mods/10-update-emulators.sh). The file
and its folder are made when missing; an existing file keeps every other line and its order, and
gets mame_buttons_profiles = "enabled" in place of the line it had, or at its end. An install
that already has a MAME.opt is changed once by Nano instead (NanoRaConfig migrateMameProfiles).
"""
import os
import re
import sys

KEY = "mame_buttons_profiles"
LINE = '%s = "enabled"' % KEY


def enable(text):
    """TEXT with the key set to "enabled"; (new text, what was done)."""
    lines = text.split("\n")
    pattern = re.compile(r"^\s*%s\s*=" % re.escape(KEY))
    found = [i for i, line in enumerate(lines) if pattern.match(line)]
    if found:
        for i in found:
            cr = lines[i].endswith("\r")
            lines[i] = LINE + ("\r" if cr else "")
        out = "\n".join(lines)
        return out, "set" if out != text else "already enabled"
    if text and not text.endswith("\n"):
        text += "\n"
    return text + LINE + "\n", "added"


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    path = sys.argv[1]
    if os.path.islink(path):
        sys.exit("mame_opt: %s is a symbolic link" % path)
    text = ""
    if os.path.exists(path):
        with open(path, encoding="utf-8", newline="") as f:
            text = f.read()
    out, what = enable(text)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(out)
    print("%s: %s %s" % (os.path.basename(path), KEY, what))


if __name__ == "__main__":
    main()
