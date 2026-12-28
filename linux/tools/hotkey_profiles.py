#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Builds Linux's hotkey profiles from the shared ones (W40-D2a, DECISIONS.md CU-W40-D2-1).

Usage:
  hotkey_profiles.py --base DIR --linux DIR [--emulators DIR] --out DIR
  hotkey_profiles.py --base DIR --linux DIR [--emulators DIR] --check

The universal hotkey profiles (mods/hotkeys/*.json, HOTKEYS.md) are Android's: nano-144 installs
every one of them, as they are, in /system/etc/gammaos/hotkeys (mods/55-hotkeys.sh, which reads
only that folder's *.json). Linux's differences are in mods/hotkeys/linux/<id>.json, one file per
profile the image ships; a profile with no Linux file is an Android emulator's and is left out.

A Linux file holds:
  "id"           the shared profile it changes (mods/hotkeys/<id>.json), or a new id with "name"
  "definitions"  the Linux emulator definitions (mods/emulators/<id>.json) the profile serves;
                 thimsy-padd picks a game's profile by its definition's id (HotkeyRouter.h)
  "actions"      actions that replace the shared ones outright, or are added. The shared "menu" is the key
                 the Android app opens its menu with, so it is left out: a Linux program's is named here
  "provision"    the rules on Linux's settings files (NanoHotkeys.cpp provisionFile); they replace
                 the shared rules, which name Android's files
  "provision_paths"
                 {Android folder: Linux folder}, for an emulator whose Linux build reads the same
                 files as its Android app (SeedlessDS, parity-17): the shared rules are kept, each
                 rule's "file" moved from the Android folder its path starts with to the Linux one.
                 A rule whose file starts with none of the folders is an error, and so is a Linux
                 folder outside /storage/.config/; with --emulators, also one outside the config.home
                 of the definitions the profile serves. Not with "provision".
  "note", "name" replace the shared text
  "menu_row"     true: Nano's Quick Menu shows "<name> Menu" over the profile's games, which runs the
                 profile's "menu" action (parity item 21, nano/NanoQuickEmuMenu.h): for an emulator
                 whose own menu opens with a key the handheld lacks (SeedlessDS: Android's Back). A
                 JSON boolean, and only with a "menu" action in the Linux file.
                 Linux only: a shared profile never carries it, so Android's Quick Menu is unchanged
  "no_menu"      {definition: why}: a definition the profile serves whose program has no menu of its own to
                 open. For the check below and the reader only: it is not in the output
  "menu_elsewhere"
                 {definition: how}: a definition the profile serves whose program has a menu that the
                 handheld's buttons open without Nano, so the Quick Menu has no row for it (RetroArch:
                 its own button combination; DECISIONS.md CU-ARCD-RA-MENU). Not in the output either
Every definition has "menu_row", or is named in one of these two, never in both, so an emulator whose
menu a handheld's buttons cannot open is not shipped by oversight (DECISIONS.md CU-ARCD-PAD-MENUS-2):
--check with --emulators, and the tests, refuse one that has none of the three.
The output is one profile per Linux file: the shared profile with those members applied, and
without the shared "provision" when the Linux file gives neither "provision" nor "provision_paths".
"""

import argparse
import json
import os
import sys

LINUX_KEYS = {"id", "name", "note", "definitions", "actions", "provision", "provision_paths", "menu_row",
              "no_menu", "menu_elsewhere"}
# Why a definition has no "menu_row", for the check and the reader: in the Linux file only.
MENU_REASONS = ("no_menu", "menu_elsewhere")
# Where every Linux emulator keeps its settings (LIBRARY-FORMAT.md 4.15): a moved rule lands there.
LINUX_CONFIG_ROOT = "/storage/.config/"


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


def _clean(path):
    """No '.', '..' or empty part (but a trailing '/')."""
    parts = path.split("/")[1:]
    return path.startswith("/") and all(p not in (".", "..") and (p or i == len(parts) - 1)
                                        for i, p in enumerate(parts))


def moved_rules(rules, paths, where, homes=None):
    """The shared rules with each file moved by provision_paths (Android folder -> Linux folder).
    homes: the config.home of each definition the profile serves (None: not checked)."""
    if not isinstance(paths, dict) or not paths:
        raise Error(f"{where}: \"provision_paths\" is not an object of folders")
    for src, dst in paths.items():
        if not (isinstance(src, str) and isinstance(dst, str) and src.endswith("/") and dst.endswith("/")
                and _clean(src) and _clean(dst)):
            raise Error(f"{where}: provision_paths {src!r}: {dst!r} needs two absolute folders ending in '/'")
        if not dst.startswith(LINUX_CONFIG_ROOT):
            raise Error(f"{where}: provision_paths moves to {dst!r}, outside {LINUX_CONFIG_ROOT}")
        if homes is not None and not any(dst == h.rstrip("/") + "/" or dst.startswith(h.rstrip("/") + "/")
                                         for h in homes):
            raise Error(f"{where}: provision_paths moves to {dst!r}, outside its definitions' config.home")
    out = []
    for rule in rules or []:
        rule = json.loads(json.dumps(rule))
        file = rule.get("file", "")
        src = next((s for s in sorted(paths, key=len, reverse=True) if file.startswith(s)), None)
        if src is None:
            raise Error(f"{where}: the shared rule on {file!r} starts with no provision_paths folder")
        rule["file"] = paths[src] + file[len(src):]
        if not _clean(rule["file"]):
            raise Error(f"{where}: the moved rule's file {rule['file']!r} is not a clean path")
        out.append(rule)
    return out


def merge(base, linux, where, homes=None):
    """The Linux profile: base (or None for a Linux-only profile) with linux's members applied.
    homes: the served definitions' config.home folders, for provision_paths' check (None: unchecked)."""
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
    paths = linux.get("provision_paths")
    if paths is not None:
        if provision is not None:
            raise Error(f"{where}: \"provision\" and \"provision_paths\" together")
        if base is None or not base.get("provision"):
            raise Error(f"{where}: \"provision_paths\" with no shared rules to move")
        provision = moved_rules(base["provision"], paths, where, homes)
    menu_row = linux.get("menu_row")
    if menu_row is not None and not isinstance(menu_row, bool):
        raise Error(f"{where}: \"menu_row\" is not true or false")
    for key in MENU_REASONS:
        reasons = linux.get(key, {})
        if not isinstance(reasons, dict) or not all(isinstance(w, str) and w.strip() for w in reasons.values()):
            raise Error(f"{where}: \"{key}\" is not an object of reasons")
        if reasons and menu_row:
            raise Error(f"{where}: \"menu_row\" and \"{key}\" together")
        strangers = sorted(set(reasons) - set(defs))
        if strangers:
            raise Error(f"{where}: \"{key}\" names {', '.join(strangers)}, not among its \"definitions\"")
    both = sorted(set(linux.get("no_menu", {})) & set(linux.get("menu_elsewhere", {})))
    if both:
        raise Error(f"{where}: {', '.join(both)} in \"no_menu\" and in \"menu_elsewhere\"")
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
        for key in MENU_REASONS:   # Android's own, one text there; the Linux file has its own
            out.pop(key, None)
        if isinstance(out.get("actions"), dict):
            out["actions"].pop("menu", None)   # the Android app's key (Back, mostly), not the Linux program's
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
            raise Error(f"{where}: \"menu_row\" needs a \"menu\" action here")
        if menu_row:
            out["menu_row"] = True
    return out


def without_menu(linux_dir, emulators_dir):
    """The emulator definitions (mods/emulators/<id>.json) that neither a Linux profile's "menu_row" nor its
    "no_menu" or "menu_elsewhere" covers, sorted: none may ship (CU-ARCD-PAD-MENUS-2)."""
    covered = set()
    for n in sorted(os.listdir(linux_dir)):
        if not n.endswith(".json") or n.startswith("."):
            continue
        linux = load(os.path.join(linux_dir, n))
        if linux.get("menu_row") is True:
            covered.update(linux.get("definitions", []))
        else:
            for key in MENU_REASONS:
                covered.update(linux.get(key, {}))
    every = {load(os.path.join(emulators_dir, n)).get("id") for n in os.listdir(emulators_dir) if n.endswith(".json")}
    return sorted(every - covered)


def config_homes(emulators_dir, ids, where):
    """The config.home of each definition (mods/emulators/<id>.json) in ids."""
    homes = []
    for d in ids:
        path = os.path.join(emulators_dir, d + ".json")
        if not os.path.isfile(path):
            raise Error(f"{where}: no definition {d!r} in {emulators_dir}")
        home = load(path).get("config", {}).get("home")
        if not isinstance(home, str) or not home:
            raise Error(f"{where}: definition {d!r} names no config.home")
        homes.append(home)
    return homes


def build(base_dir, linux_dir, emulators_dir=None):
    """{file name: profile} for every Linux file; raises Error on the first problem. emulators_dir: the
    definitions (mods/emulators), for provision_paths' config.home check (None: not checked)."""
    names = sorted(n for n in os.listdir(linux_dir) if n.endswith(".json") and not n.startswith("."))
    out, served = {}, {}
    for n in names:
        where = os.path.join(linux_dir, n)
        linux = load(where)
        if linux.get("id") != n[:-5]:
            raise Error(f"{where}: the file is not named for its id {linux.get('id')!r}")
        base_path = os.path.join(base_dir, n)
        base = load(base_path) if os.path.isfile(base_path) else None
        homes = None
        if emulators_dir is not None and "provision_paths" in linux:
            homes = config_homes(emulators_dir, linux.get("definitions", []), where)
        profile = merge(base, linux, where, homes)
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
    ap.add_argument("--emulators", help="the emulator definitions (mods/emulators), to check provision_paths")
    group = ap.add_mutually_exclusive_group(required=True)
    group.add_argument("--out", help="where to write Linux's profiles")
    group.add_argument("--check", action="store_true", help="only check the Linux files")
    args = ap.parse_args(argv)
    try:
        profiles = build(args.base, args.linux, args.emulators)
        bare = without_menu(args.linux, args.emulators) if args.check and args.emulators else []
        if bare:
            raise Error(f"no \"menu_row\", \"no_menu\" or \"menu_elsewhere\" for {', '.join(bare)}")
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
