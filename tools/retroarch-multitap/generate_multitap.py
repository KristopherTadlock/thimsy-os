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
A user's own game remap or options file is never touched or merged
into; the file Nano writes merges the user's core-level keys under the
adapter keys, so it does not shadow them (NanoRaConfig writeMultitapOnce).

Multitap is OFF by default for every game (owner, 2026-12-21: "it
should only be Enabled when the game supports it"): a row exists only
for a game audited as supporting simultaneous 3+ players with the
adapter the row writes. `users` is the maximum player count and
libretro-database has no field distinguishing simultaneous from
alternating/hotseat play (Pinball Dreams at 8 is hotseat), so
adapters.json carries a per-system "deny_alternating" audit (2026-12-21:
every users>=3 base title classified; alternating, 2P-max, link-only,
other-peripheral, adapter-mismatch and uncertain titles get no row)
and per-title "overrides" where the supported adapter differs from
the system default (EA 4-Way Play, Team Player in port 1, PlayStation
multitap in port 2, NES expansion-port adapter).
The deny list alone would be fail-open (a title the audit never saw,
from a newer database, would get an adapter), so the table is built from
an allow list too: adapters.json "allow_simultaneous" names, per system,
the audited simultaneous base titles. A title with users >= 3 that is in
neither list stops the generator and is named, so a database update
forces a new audit instead of silently enabling a multitap.
The output records the database checkout's HEAD commit
("libretro_database_commit", null when DATABASE_DIR is not a git
checkout) so the table can be regenerated reproducibly.

usage: generate_multitap.py DATABASE_DIR ADAPTERS_JSON OUT_JSON

DATABASE_DIR is a libretro-database checkout. ADAPTERS_JSON (adapters.json
beside this script) names, per system, the database file as a path under
DATABASE_DIR (the `users` data lives in `metadat/maxusers/*.dat`, where the
game name is the entry's `comment` field, and for PlayStation in
`metadat/Sony - PlayStation.dat`, where it is `name`), the shipped core's
RetroArch config folder, and the adapter variants: a list of
{"min_users", "remap", "options"}; the variant with the highest
min_users <= the game's users applies (some cores need a second multitap
for 6+ players). A legacy single "adapter" object counts as min_users 3.
A system with "adapter": null and an "excluded" reason is skipped on
purpose (PC Engine: Beetle PCE Fast's multitap is always on, so there is
nothing to write). Any other empty adapter is an error, never a guess.

The output table carries a "coverage" object: per system, how many
database entries carried a users field and how many rows were emitted, so
a system whose database has no users data (Saturn, Sega CD at the time of
writing) shows up as an explicit zero, not a silent gap.

Output rows: {"system", "core", "game", "users", "remap": {key: value},
"options": {key: value}} sorted by (system, game, core), keys sorted in
the JSON, duplicate game entries merged at the highest users count: the
output is byte-identical whatever order the filesystem or the adapters
file lists things in (M8).
"""

import json
import os
import re
import subprocess
import sys

# A .dat entry: game ( ... ) with name "..." (or comment "..." in
# metadat/maxusers) and users N, in any order. Values may be quoted;
# names may contain escaped quotes.
GAME_RE = re.compile(r"\bgame\s*\(", re.S)
# Fields at a line start only: a description string mentioning name/users
# must not be read as the entry's fields.
NAME_RE = re.compile(r'^\s*name\s+"((?:[^"\\]|\\.)*)"', re.M)
COMMENT_RE = re.compile(r'^\s*comment\s+"((?:[^"\\]|\\.)*)"', re.M)
USERS_RE = re.compile(r'^\s*users\s+"?(\d+)"?', re.M)
# A few entries are named for their file ("NCAA March Madness '98 (USA).cue"). RetroArch names a
# per-game file after the content's file name without its extension, so a row that kept it would
# write "<title>.cue.opt", which nothing reads (review PROV-3).
CONTENT_EXT_RE = re.compile(r"\.(?:cue|bin|chd|iso|img|m3u)$", re.I)


def dat_games(text):
    """(name, users) for every game entry in a libretro-database .dat file,
    the name without a disc image's extension (CONTENT_EXT_RE)."""
    out = []
    starts = [m.start() for m in GAME_RE.finditer(text)]
    starts.append(len(text))
    for a, b in zip(starts, starts[1:]):
        entry = text[a:b]
        name = NAME_RE.search(entry) or COMMENT_RE.search(entry)
        users = USERS_RE.search(entry)
        if name and users:
            unescaped = name.group(1).replace("\\\\", "\x00").replace('\\"', '"').replace("\x00", "\\")
            out.append((CONTENT_EXT_RE.sub("", unescaped), int(users.group(1))))
    return out


def find_dat(database, filename):
    # A path with a folder is taken as given, under the database root:
    # basenames alone are ambiguous (the same system name appears in dat/,
    # metadat/ and metadat/maxusers/, and only some carry users).
    if "/" in filename:
        if filename.startswith("/") or ".." in filename.split("/"):
            raise SystemExit("%s: dat path escapes the database" % filename)
        path = os.path.join(database, filename)
        return path if os.path.isfile(path) else None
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


def variants_of(system, spec):
    """[(min_users, remap, options)] sorted, or None if excluded."""
    if spec.get("adapter") is None and "adapters" not in spec:
        if spec.get("excluded"):
            return None
        raise SystemExit(
            "%s: adapter not filled in (device id / core option "
            "UNVERIFIED, design section 24); read the core first" % system)
    raw = spec.get("adapters")
    if raw is None:
        raw = [dict(spec["adapter"], min_users=3)]
    out = []
    for v in raw:
        remap = v.get("remap") or {}
        options = v.get("options") or {}
        if not remap and not options:
            raise SystemExit(
                "%s: adapter variant not filled in (device id / core "
                "option UNVERIFIED, design section 24); read the core "
                "first" % system)
        out.append((int(v.get("min_users", 3)),
                    dict(sorted(remap.items())),
                    dict(sorted(options.items()))))
    out.sort(key=lambda v: v[0])
    for a, b in zip(out, out[1:]):
        if a[0] == b[0]:
            raise SystemExit(
                "%s: two adapter variants with min_users %d" % (system, a[0]))
    return out


def base_title(game):
    """The title without region/revision parentheticals: "Pinball Dreams
    (USA) (Beta 1)" -> "Pinball Dreams", for the deny list."""
    return game.split(" (")[0].strip()


# A multi-disc game's disc tag: "(Disc 2 of 3)", "(Disk 4)".
DISC_TAG_RE = re.compile(r"\s*\((?:Disc|Disk) \d+(?: of \d+)?\)")


def playlist_title(game):
    """The title RetroArch names a multi-disc game's per-game files by, or None
    for a game with no disc tag. RetroArch names .opt/.rmp files after the
    launched content's file name; a multi-disc game is launched through its
    .m3u playlist (Thimsy's, and every frontend's), whose name is the title
    WITHOUT the disc tag ("Tales of Destiny II (USA) (Disc 3 of 3)" ->
    "Tales of Destiny II (USA)"); the database has one entry per disc, so
    rows named for the discs alone never match a playlist launch (review
    NR-9)."""
    if not DISC_TAG_RE.search(game):
        return None
    title = " ".join(DISC_TAG_RE.sub("", game).split())
    return title if title and title != game else None


def add_playlist_rows(rows):
    """ROWS plus, per core, one row for each multi-disc game's playlist title
    (playlist_title), with the adapter of its first disc. The per-disc rows
    stay: a single disc launched on its own (.chd, .cue) is named by its disc.
    A title the database already has a row for is left as it is."""
    have = {(r["system"], r["core"], r["game"]) for r in rows}
    extra = {}
    for row in sorted(rows, key=lambda r: (r["system"], r["core"], r["game"])):
        title = playlist_title(row["game"])
        if title is None:
            continue
        key = (row["system"], row["core"], title)
        if key in have or key in extra:
            continue
        extra[key] = {
            "system": row["system"],
            "core": row["core"],
            "game": title,
            "users": row["users"],
            "remap": dict(row["remap"]),
            "options": dict(row["options"]),
        }
    return list(rows) + list(extra.values())


def sort_rows(rows):
    return sorted(rows, key=lambda r: (r["system"], r["game"], r["core"], r["users"]))


def database_commit(database):
    """DATABASE_DIR's HEAD commit, or None when it is not itself a git
    checkout root (a tarball, or a folder inside some other repo whose
    HEAD is not the database's): recorded in the table, never guessed."""
    if not os.path.exists(os.path.join(database, ".git")):
        return None
    try:
        out = subprocess.run(["git", "-C", database, "rev-parse", "HEAD"],
                             capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.SubprocessError):
        return None
    commit = out.stdout.strip()
    return commit if out.returncode == 0 and re.fullmatch(r"[0-9a-f]{40}", commit) else None


def _deny_for(deny_alternating, system):
    """Per-system deny set. A plain list is the legacy global form."""
    if isinstance(deny_alternating, dict):
        return {base_title(g) for g in deny_alternating.get(system, [])}
    return {base_title(g) for g in deny_alternating}


def _allow_for(allow, system):
    """Per-system allow set of base titles; None = no allow list given
    (the legacy deny-only form, used by tests of the parser)."""
    if allow is None:
        return None
    return {base_title(g) for g in allow.get(system, [])}


def generate(database, adapters, deny_alternating=(), overrides=None,
             allow_simultaneous=None):
    rows, _coverage = generate_with_coverage(
        database, adapters, deny_alternating, overrides, allow_simultaneous)
    return rows


def generate_with_coverage(database, adapters, deny_alternating=(),
                           overrides=None, allow_simultaneous=None):
    overrides = overrides or {}
    unaudited = []
    rows = []
    coverage = {}
    for system in sorted(adapters):
        spec = adapters[system]
        variants = variants_of(system, spec)
        if variants is None:
            coverage[system] = {"excluded": spec["excluded"],
                                "entries_with_users": 0, "rows": 0}
            continue
        path = find_dat(database, spec["dat"])
        if path is None:
            raise SystemExit("%s: %s not found under %s"
                             % (system, spec["dat"], database))
        with open(path, encoding="utf-8", errors="replace") as f:
            games = dat_games(f.read())
        denied = 0
        deny = _deny_for(deny_alternating, system)
        allow = _allow_for(allow_simultaneous, system)
        for name, users in games:
            if users >= 3 and base_title(name) in deny:
                denied += 1
                continue
            if users >= 3 and allow is not None and base_title(name) not in allow:
                # Neither audited as simultaneous nor denied: no adapter
                # is ever a guess (owner 2026-12-21).
                unaudited.append("%s: %s (users %d)" % (system, name, users))
                continue
            if users >= 3:
                applicable = [v for v in variants if v[0] <= users]
                if not applicable:
                    raise SystemExit(
                        "%s: %r has %d users but no adapter variant applies "
                        "(lowest min_users %d); read the core first"
                        % (system, name, users, variants[0][0]))
                _min, remap, options = max(applicable, key=lambda v: v[0])
                override = (overrides.get(system) or {}).get(base_title(name))
                if override:
                    remap = dict(sorted((override.get("remap") or {}).items()))
                    options = dict(sorted(
                        (override.get("options") or {}).items()))
                rows.append({
                    "system": system,
                    "core": spec["core"],
                    "game": name,
                    "users": users,
                    "remap": dict(remap),
                    "options": dict(options),
                })
        coverage[system] = {"dat": spec["dat"],
                            "denied_alternating": denied,
                            "entries_with_users": len(games),
                            "rows": 0}
    if unaudited:
        raise SystemExit(
            "%d titles with users >= 3 are in neither allow_simultaneous "
            "nor deny_alternating (a newer database than the audit?): audit "
            "them, then list them in adapters.json:\n  %s"
            % (len(unaudited), "\n  ".join(sorted(set(unaudited))[:40])))
    # One row per (system, core, game): duplicate database entries merge at
    # the highest users count, never two rows in filesystem order. The
    # variant follows the merged (highest) users count.
    merged = {}
    for row in rows:
        key = (row["system"], row["core"], row["game"])
        if key not in merged or row["users"] > merged[key]["users"]:
            merged[key] = row
    rows = sort_rows(add_playlist_rows(merged.values()))
    for system in coverage:
        if "excluded" not in coverage[system]:
            coverage[system]["rows"] = sum(
                1 for r in rows if r["system"] == system)
    return rows, coverage


def main(argv):
    if len(argv) != 4:
        print("usage: generate_multitap.py DATABASE_DIR ADAPTERS_JSON "
              "OUT_JSON", file=sys.stderr)
        return 2
    database, adapters_path, out_path = argv[1:4]
    with open(adapters_path, encoding="utf-8") as f:
        adapters_doc = json.load(f)
    adapters = adapters_doc["systems"]
    deny = adapters_doc.get("deny_alternating", [])
    overrides = adapters_doc.get("overrides", {})
    allow = adapters_doc.get("allow_simultaneous")
    if not isinstance(allow, dict):
        raise SystemExit("adapters.json has no allow_simultaneous list: the "
                         "table is built from audited titles only")
    rows, coverage = generate_with_coverage(database, adapters, deny,
                                            overrides, allow)
    table = {
        "version": 1,
        "about": "RetroArch multitap games (player_slots_plan.md section "
                 "15.1.3, Q12): generated from libretro-database's users "
                 "field by tools/retroarch-multitap/generate_multitap.py. "
                 "Nano writes each row's remap (and options) once, only "
                 "where the game's file does not exist yet, merged over "
                 "the user's core-level keys. A multi-disc game also gets "
                 "a row for its playlist title (the .m3u's name, which is "
                 "what RetroArch names its per-game files by), the title "
                 "without the disc tag. Coverage records each "
                 "system's database entries and emitted rows; a zero-row "
                 "system has no users data upstream. deny_alternating "
                 "titles (alternating/hotseat) get no row; "
                 "libretro_database_commit pins the database checkout.",
        "coverage": coverage,
        "deny_alternating": (
            {system: sorted({base_title(g) for g in titles})
             for system, titles in sorted(deny.items())}
            if isinstance(deny, dict)
            else sorted({base_title(g) for g in deny})),
        "overrides": overrides,
        "games": rows,
        "libretro_database_commit": database_commit(database),
    }
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(table, f, indent=1, ensure_ascii=False, sort_keys=True)
        f.write("\n")
    for system in sorted(coverage):
        c = coverage[system]
        if "excluded" in c:
            print("%s: excluded (%s)" % (system, c["excluded"]))
        else:
            print("%s: %d rows from %d entries with users (%s)"
                  % (system, c["rows"], c["entries_with_users"], c["dat"]))
    print("%d multitap games -> %s" % (len(rows), out_path))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
