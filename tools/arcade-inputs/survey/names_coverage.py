#!/usr/bin/env python3
"""How many arcade sets the Button Map names, per table and source (arcade_controls_plan.md §15.1,
§15.6). A survey: reads the committed tables, writes nothing.

usage: names_coverage.py [TABLE_DIR] [--popular FILE] [--list]

TABLE_DIR  mods/buttonmap-arcade (default). A set counts once per table (=parent clones included);
           only sets with button positions ("N", not "~N") and at least one button are counted.
           Names come from the set's own labels (the core's source, or Thimsy's names when the line
           carries names=thimsy) or, for a line with names=fbneo:SET, FinalBurn Neo's labels of SET
           in fbneo.tsv, as Nano reads them.
--popular  the popular titles (survey/popular.txt): which source names each in each table.
"""
import argparse
import collections
import os

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
TABLES = (("mamearcade", "mame.tsv"), ("fbneo", "fbneo.tsv"), ("mame2003_plus", "mame2003_plus.tsv"))


def load(path):
    rows = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            p = line.rstrip("\n").split("\t")
            rows[p[0]] = p
    out = {}
    for name, p in rows.items():
        if len(p) == 2 and p[1].startswith("="):
            parent = rows.get(p[1][1:])
            out[name] = (parent, True)
        else:
            out[name] = (p, False)
    return out


def field(p, i):
    return p[i] if p is not None and len(p) > i else ""


def names_of(p, fb):
    """(labels, source): source "core", "thimsy", "fbneo" or "" (generic)."""
    labels = field(p, 7).split("|") if field(p, 7) else []
    extras = field(p, 8).split(";") if field(p, 8) else []
    src = ""
    for e in extras:
        if e == "names=thimsy":
            src = "thimsy"
        elif e.startswith("names=fbneo:") and fb is not None:
            fp = fb.get(e.split(":", 1)[1], (None, False))[0]
            labels = field(fp, 7).split("|") if field(fp, 7) else []
            src = "fbneo"
    if not any(labels):
        return labels, ""
    return labels, src or "core"


def coverage(table_dir):
    fb = load(os.path.join(table_dir, "fbneo.tsv"))
    out = {}
    for core, fn in TABLES:
        t = fb if core == "fbneo" else load(os.path.join(table_dir, fn))
        c = collections.Counter()
        for name, (p, _) in t.items():
            b = field(p, 5)
            if not b or b.startswith("~") or b == "0":
                continue
            n = int(b)
            c["sets"] += 1
            labels, src = names_of(p, fb)
            named = sum(1 for x in labels[:n] if x)
            if not named:
                continue
            c["named"] += 1
            c["named_" + src] += 1
            if named >= n:
                c["full"] += 1
        out[core] = c
    return out


def popular(table_dir, games):
    fb = load(os.path.join(table_dir, "fbneo.tsv"))
    res = {}
    for core, fn in TABLES:
        t = fb if core == "fbneo" else load(os.path.join(table_dir, fn))
        for g in games:
            p = t.get(g, (None, False))[0]
            if p is None:
                res[(core, g)] = "-"
                continue
            b = field(p, 5)
            if not b or b.lstrip("~") == "0":
                res[(core, g)] = "no buttons"
                continue
            _, src = names_of(p, fb)
            res[(core, g)] = src or ("generic" if not b.startswith("~") else "count only")
    return res


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("tables", nargs="?", default=os.path.join(ROOT, "mods", "buttonmap-arcade"))
    ap.add_argument("--popular", default=os.path.join(HERE, "popular.txt"))
    ap.add_argument("--list", action="store_true")
    a = ap.parse_args(argv)
    for core, c in coverage(a.tables).items():
        print("%-14s sets with buttons %5d  named %5d (%.1f%%)  fully %5d  by core %d, FinalBurn Neo %d, Thimsy %d"
              % (core, c["sets"], c["named"], 100.0 * c["named"] / max(1, c["sets"]), c["full"],
                 c["named_core"], c["named_fbneo"], c["named_thimsy"]))
    games = []
    with open(a.popular, encoding="utf-8") as f:
        for line in f:
            games += line.split("#", 1)[0].split()
    res = popular(a.tables, games)
    for core, _ in TABLES:
        c = collections.Counter(res[(core, g)] for g in games)
        named = c["core"] + c["fbneo"] + c["thimsy"]
        print("%-14s popular %d: named %d (core %d, FinalBurn Neo %d, Thimsy %d), generic %d, no buttons %d, "
              "count only %d, not in the table %d"
              % (core, len(games), named, c["core"], c["fbneo"], c["thimsy"], c["generic"], c["no buttons"],
                 c["count only"], c["-"]))
    if a.list:
        for g in games:
            print("%-10s %s" % (g, "  ".join("%s:%s" % (core, res[(core, g)]) for core, _ in TABLES)))


if __name__ == "__main__":
    main()
