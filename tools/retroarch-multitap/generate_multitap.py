#!/usr/bin/env python3
"""Generates Thimsy's RetroArch multitap table (player_slots_plan.md
section 15.1.3, owner decision Q12).

A multitap plugged in for every game breaks some that do not expect one, so
Thimsy plugs it in only for games that use it: at build time this reads
libretro-database's `users` field (how many players each game supports) for
the systems that need an adapter for 3+ players, and writes one row per
game with `users` of 3 or more. Nano ships the table and writes, once per
game and only where no file exists yet (onceFile), a game remap holding
only the `input_libretro_device_pN` keys the adapter needs, plus the core
option in a game options file where the core sets the adapter that way.
A user's own remap or options file is never touched or merged into.

usage: generate_multitap.py DATABASE_DIR ADAPTERS_JSON OUT_JSON

DATABASE_DIR is a libretro-database checkout (its `metadat/` or `rdb/`
`.dat` files are read; either layout works, the search is recursive).
ADAPTERS_JSON (adapters.json beside this script) names, per system, the
database file, the shipped core, and the adapter: the remap keys and/or
the core option. Each core's exact device id and option name is UNVERIFIED
until read per core (design section 24, phase 7 reads them), so a system
whose adapter is not filled in yet is an error here, never a guess: fill
adapters.json from the core's own device list first.

Output rows: {"system", "core", "game", "users", "remap": {key: value},
"options": {key: value}} sorted by (system, game, core), keys sorted in
the JSON, duplicate game entries merged at the highest users count, and an
ambiguous .dat basename (the same file name in two folders) refused: the
output is byte-identical whatever order the filesystem or the adapters
file lists things in (M8).
"""

import json
import os
import re
import sys

# A .dat entry: game ( ... ) with name "..." and users N, in any order.
# Values may be quoted; names may contain escaped quotes.
GAME_RE = re.compile(r"\bgame\s*\(", re.S)
NAME_RE = re.compile(r'\bname\s+"((?:[^"\\]|\\.)*)"')
USERS_RE = re.compile(r'\busers\s+"?(\d+)"?')


def dat_games(text):
    """(name, users) for every game entry in a libretro-database .dat file."""
    out = []
    starts = [m.start() for m in GAME_RE.finditer(text)]
    starts.append(len(text))
    for a, b in zip(starts, starts[1:]):
        entry = text[a:b]
        name = NAME_RE.search(entry)
        users = USERS_RE.search(entry)
        if name and users:
            out.append((name.group(1).replace('\\"', '"'), int(users.group(1))))
    return out


def find_dat(database, filename):
    matches = []
    for root, dirs, files in os.walk(database):
        dirs.sort()
        if filename in files:
            matches.append(os.path.join(root, filename))
    matches.sort()
    if len(matches) > 1:
        raise SystemExit(
            "%s: ambiguous, found in %s; name the folder in adapters.json"
            % (filename, ", ".join(matches)))
    return matches[0] if matches else None


def generate(database, adapters):
    rows = []
    for system in sorted(adapters):
        spec = adapters[system]
        adapter = spec.get("adapter") or {}
        remap = adapter.get("remap") or {}
        options = adapter.get("options") or {}
        if not remap and not options:
            raise SystemExit(
                "%s: adapter not filled in (device id / core option "
                "UNVERIFIED, design section 24); read the core first" % system)
        path = find_dat(database, spec["dat"])
        if path is None:
            raise SystemExit("%s: %s not found under %s"
                             % (system, spec["dat"], database))
        with open(path, encoding="utf-8", errors="replace") as f:
            games = dat_games(f.read())
        for name, users in games:
            if users >= 3:
                rows.append({
                    "system": system,
                    "core": spec["core"],
                    "game": name,
                    "users": users,
                    "remap": dict(sorted(remap.items())),
                    "options": dict(sorted(options.items())),
                })
    # One row per (system, core, game): duplicate database entries merge at
    # the highest users count, never two rows in filesystem order.
    merged = {}
    for row in rows:
        key = (row["system"], row["core"], row["game"])
        if key not in merged or row["users"] > merged[key]["users"]:
            merged[key] = row
    return sorted(merged.values(),
                  key=lambda r: (r["system"], r["game"], r["core"], r["users"]))


def main(argv):
    if len(argv) != 4:
        print(__doc__.strip().splitlines()[-8], file=sys.stderr)
        return 2
    database, adapters_path, out_path = argv[1:4]
    with open(adapters_path, encoding="utf-8") as f:
        adapters = json.load(f)["systems"]
    rows = generate(database, adapters)
    table = {
        "version": 1,
        "about": "RetroArch multitap games (player_slots_plan.md section "
                 "15.1.3, Q12): generated from libretro-database's users "
                 "field by tools/retroarch-multitap/generate_multitap.py. "
                 "Nano writes each row's remap (and options) once, only "
                 "where the game's file does not exist yet.",
        "games": rows,
    }
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(table, f, indent=1, ensure_ascii=False, sort_keys=True)
        f.write("\n")
    print("%d multitap games -> %s" % (len(rows), out_path))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
