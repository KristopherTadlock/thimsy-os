#!/usr/bin/env python3
"""Where MAME 2003-Plus (MAME 0.78) reads player 1's buttons, per set, from its drivers' INPUT_PORTS
(arcade_controls_plan.md §15.6): a position check, never a name check.

usage: mame078_ports.py M2003_SRC [set ...]     prints what it finds (a check by hand)

M2003_SRC is libretro/mame2003-plus-libretro at the pinned commit (fetch_sources.sh: a sparse clone
of src/drivers). Nothing is compiled or run: the C is read as text, with mame_portnames.py's reader
(comments, macro calls, the drivers' own #define macros). MAME 0.78's ports have no tags: a port is
"#n", the n-th PORT_START of the game's INPUT_PORTS. For every GAME / GAMEX / GAMEC / GAMECX / GAMEB /
GAMEBX it gives, for player 1 (IPF_PLAYER1 or none; not IPF_COCKTAIL), where each IPT_BUTTONk and
the joystick, coin and start are read: {k: {("#n", mask)}, "up": ...}. button_order.py ties those
ports to MAME 0.289's by the joystick, coin and start, and then compares the buttons. No names are
read: controls.c and the drivers' PORT_BITX names stay out (decision D5).
"""
import collections
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import mame_portnames  # noqa: E402
from mame_portnames import MAX_DEPTH, calls, int_value, read_args, strip_comments  # noqa: E402

WHERE = {"IPT_JOYSTICK_UP": "up", "IPT_JOYSTICK_DOWN": "down", "IPT_JOYSTICK_LEFT": "left",
         "IPT_JOYSTICK_RIGHT": "right", "IPT_COIN1": "coin", "IPT_START1": "start"}
# Field macros: index of the mask and of the type argument.
FIELDS = {"PORT_BIT": (0, 2), "PORT_BITX": (0, 2), "PORT_BIT_IMPULSE": (0, 2), "PORT_BITX_IMPULSE": (0, 2),
          "PORT_ANALOG": (0, 2), "PORT_ANALOGX": (0, 2)}
# The input ports argument of each GAME macro.
GAME_INPUT = {"GAME": 4, "GAMEX": 4, "GAMEC": 4, "GAMECX": 4, "GAMEB": 5, "GAMEBX": 5}


class Source(mame_portnames.Source):
    def add_file(self, rel, text):
        text = strip_comments(text)
        self.add_macros(rel, text)
        for m in re.finditer(r"\bINPUT_PORTS_START\s*\(\s*(\w+)\s*\)(.*?)\bINPUT_PORTS_END\b", text, re.S):
            self.blocks.setdefault(m.group(1), (rel, m.group(2)))
        for m in re.finditer(r"(?<![\w#])(GAME[A-Z]*)\s*\(", text):
            idx = GAME_INPUT.get(m.group(1))
            if idx is None:
                continue
            args, _ = read_args(text, m.end() - 1)
            if args and len(args) > idx:
                name, ports = args[1].strip(), args[idx].strip()
                if re.fullmatch(r"\w+", name) and re.fullmatch(r"\w+", ports):
                    self.games.setdefault(name, (rel, ports))


class Evaluator:
    def __init__(self, src):
        self.src = src

    def run(self, ports_name):
        self.where, self.port, self.n = {}, None, 0
        e = self.src.blocks.get(ports_name)
        if e is None:
            raise mame_portnames.Unread("no ports " + ports_name)
        self.body(e[1], e[0], 0)
        return self.where

    def body(self, text, rel, depth):
        if depth > MAX_DEPTH:
            raise mame_portnames.Unread("macros that never end")
        for name, args in calls(text):
            self.statement(name, args, rel, depth)

    def statement(self, name, args, rel, depth):
        if name == "PORT_START":
            self.port = "#%d" % self.n
            self.n += 1
        elif name in FIELDS:
            mi, ti = FIELDS[name]
            if self.port is None or not args or len(args) <= ti:
                return
            mask = int_value(args[mi])
            words = self.src.type_words(args[ti], rel)
            player = 1
            for w in words:
                m = re.fullmatch(r"IPF_PLAYER(\d)", w)
                if m:
                    player = int(m.group(1))
            if player != 1 or "IPF_COCKTAIL" in words or mask is None:
                return
            for w in words:
                m = re.fullmatch(r"IPT_BUTTON(\d+)", w)
                key = int(m.group(1)) if m else WHERE.get(w)
                if key is not None:
                    self.where.setdefault(key, set()).add((self.port, mask))
        else:
            e = self.src.expand(name, args, rel)
            if e is not None:
                self.body(e[0], e[1], depth + 1)


def scan(src_root, sets=None, report=None):
    """{set: {k or "up" ...: {("#n", mask)}}} for every game under src_root/src/drivers whose ports could
    be read; report (a Counter) gets the reasons for the others."""
    src = Source()
    base = os.path.join(src_root, "src", "drivers")
    for fn in sorted(os.listdir(base)):
        if fn.endswith((".c", ".h")):
            with open(os.path.join(base, fn), encoding="latin-1") as f:
                src.add_file(fn, f.read())
    ev = Evaluator(src)
    out = {}
    for name, (_, ports) in src.games.items():
        if sets is not None and name not in sets:
            continue
        try:
            out[name] = src.settle(lambda: ev.run(ports))
        except mame_portnames.Unread as e:
            # merge.py cannot prove its order, so MAME 0.289's names go on by number (rr2-4).
            if report is not None:
                report["MAME 2003-Plus's ports not read: %s" % e] += 1
    return out


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if not argv:
        sys.exit(__doc__.split("\n\n")[1])
    report = collections.Counter()
    res = scan(argv[0], set(argv[1:]) or None, report)
    for name in sorted(res):
        w = res[name]
        keys = sorted(k for k in w if isinstance(k, int)) + [k for k in WHERE.values() if k in w]
        print("%s\t%s" % (name, " ".join("%s=%s" % (k, ",".join("%s/0x%x" % t for t in sorted(w[k]))) for k in keys)))
    for key in sorted(report):
        print("%s: %d" % (key, report[key]), file=sys.stderr)


if __name__ == "__main__":
    main()
