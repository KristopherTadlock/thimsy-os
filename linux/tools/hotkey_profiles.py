#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Builds Linux's hotkey profiles from the shared ones (W40-D2a, DECISIONS.md CU-W40-D2-1).

Usage:
  hotkey_profiles.py --base DIR --linux DIR --out DIR
  hotkey_profiles.py --base DIR --linux DIR --check

The universal hotkey profiles (mods/hotkeys/*.json, HOTKEYS.md) are Android's: nano-144 installs
every one of them, as they are, in /system/etc/gammaos/hotkeys (mods/55-hotkeys.sh, which reads
only that folder's *.json). Linux's differences are in mods/hotkeys/linux/<id>.json, one file per
profile the image ships; a profile with no Linux file is an Android emulator's and is left out.

A Linux file holds:
  "id"           the shared profile it changes (mods/hotkeys/<id>.json), or a new id with "name"
  "definitions"  the Linux emulator definitions (mods/emulators/<id>.json) the profile serves;
                 thimsy-padd picks a game's profile by its definition's id (HotkeyRouter.h)
  "actions"      actions that replace the shared ones outright, or are added ("menu")
  "provision"    the rules on Linux's settings files (NanoHotkeys.cpp provisionFile); they replace
                 the shared rules, which name Android's files
  "note", "name" replace the shared text
  "menu_row"     true: Nano's Quick Menu shows "<name> Menu" over the profile's games, which runs the
                 profile's "menu" action (parity item 21, nano/NanoQuickEmuMenu.h): for an emulator
                 whose own menu opens with a key the handheld lacks (SeedlessDS: Android's Back). A
                 JSON boolean, and only with a "menu" action (the Linux file's or the shared one's).
                 Linux only: a shared profile never carries it, so Android's Quick Menu is unchanged
The output is one profile per Linux file: the shared profile with those members applied, and
without the shared "provision" when the Linux file gives none.
"""

import argparse
import json
import os
import sys

LINUX_KEYS = {"id", "name", "note", "definitions", "actions", "provision", "menu_row"}


class Error(Exception):
    pass


def load(path):
    try:
        with open(path, encoding="utf-8") as f:
            doc = json.load(f)
    except (OSError, ValueError) as e:
        raise Error(f"{path}: {e}") from e
    if not isinstance(doc, dict):
        raise Error(f"{path}: not a JSON object")
    return doc


def merge(base, linux, where):
    """The Linux profile: base (or None for a Linux-only profile) with linux's members applied."""
    unknown = sorted(set(linux) - LINUX_KEYS)
    if unknown:
        raise Error(f"{where}: unknown members {', '.join(unknown)}")
    pid = linux.get("id")
    if not isinstance(pid, str) or not pid:
        raise Error(f"{where}: no \"id\"")
    defs = linux.get("definitions", [])
    if not isinstance(defs, list) or not all(isinstance(d, str) and d for d in defs):
        raise Error(f"{where}: \"definitions\" is not a list of ids")
    actions = linux.get("actions", {})
    if not isinstance(actions, dict) or not all(isinstance(a, dict) and "driver" in a for a in actions.values()):
        raise Error(f"{where}: every action needs an object with a \"driver\"")
    provision = linux.get("provision")
    if provision is not None and not isinstance(provision, list):
        raise Error(f"{where}: \"provision\" is not a list")
    menu_row = linux.get("menu_row")
    if menu_row is not None and not isinstance(menu_row, bool):
        raise Error(f"{where}: \"menu_row\" is not true or false")
    if base is not None and "menu_row" in base:
        raise Error(f"{where}: the shared profile has \"menu_row\"; it is Linux's only (Android's Quick Menu has no such row)")
    if base is None:
        if "name" not in linux:
            raise Error(f"{where}: a profile with no shared one needs a \"name\"")
        out = {"id": pid, "packages": [], "actions": {}}
    else:
        if base.get("id") != pid:
            raise Error(f"{where}: its id {pid!r} is not the shared profile's {base.get('id')!r}")
        out = json.loads(json.dumps(base))   # a deep copy, in the shared file's order
        out.pop("provision", None)
    for key in ("name", "note"):
        if key in linux:
            out[key] = linux[key]
    if defs:
        out["definitions"] = defs
    out.setdefault("actions", {})
    for name, action in actions.items():
        out["actions"][name] = action
    if provision:
        out["provision"] = provision
    if menu_row is not None:
        if menu_row and not isinstance(out["actions"].get("menu"), dict):
            raise Error(f"{where}: \"menu_row\" needs a \"menu\" action, here or in the shared profile")
        if menu_row:
            out["menu_row"] = True
    return out


def build(base_dir, linux_dir):
    """{file name: profile} for every Linux file; raises Error on the first problem."""
    names = sorted(n for n in os.listdir(linux_dir) if n.endswith(".json") and not n.startswith("."))
    out, served = {}, {}
    for n in names:
        where = os.path.join(linux_dir, n)
        linux = load(where)
        if linux.get("id") != n[:-5]:
            raise Error(f"{where}: the file is not named for its id {linux.get('id')!r}")
        base_path = os.path.join(base_dir, n)
        base = load(base_path) if os.path.isfile(base_path) else None
        profile = merge(base, linux, where)
        for d in profile.get("definitions", []):
            if d in served:
                raise Error(f"{where}: definition {d!r} is already served by {served[d]}")
            served[d] = n
        out[n] = profile
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--base", required=True, help="the shared profiles (mods/hotkeys)")
    ap.add_argument("--linux", required=True, help="Linux's changes (mods/hotkeys/linux)")
    group = ap.add_mutually_exclusive_group(required=True)
    group.add_argument("--out", help="where to write Linux's profiles")
    group.add_argument("--check", action="store_true", help="only check the Linux files")
    args = ap.parse_args(argv)
    try:
        profiles = build(args.base, args.linux)
    except Error as e:
        print(f"hotkey_profiles: {e}", file=sys.stderr)
        return 1
    if args.check:
        print(f"hotkey_profiles: {len(profiles)} Linux profiles")
        return 0
    os.makedirs(args.out, exist_ok=True)
    for name, profile in profiles.items():
        with open(os.path.join(args.out, name), "w", encoding="utf-8") as f:
            json.dump(profile, f, indent=2, ensure_ascii=False)
            f.write("\n")
    print(f"hotkey_profiles: wrote {len(profiles)} profiles to {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
