#!/usr/bin/env python3
"""MAME's own button names per set, from the drivers' INPUT_PORTS blocks (arcade_controls_plan.md §9).

usage: mame_portnames.py MAME_SRC [set ...]     prints what it finds (a check by hand)

MAME_SRC is a checkout of mamedev/mame at the tag of the shipped MAME (fetch_sources.sh fetches
src/mame/** and src/emu/inpttype.ipp of mame0289). Nothing is compiled or run: the C++ is read as
text. The parser knows the port macros (PORT_START, PORT_INCLUDE, PORT_MODIFY, PORT_BIT, PORT_NAME,
PORT_PLAYER, the dip switch and service fields that take bits away from a button), expands the
drivers' own #define macros that hold port macros, and ties each GAME() / GAMEL() to its ports.

For every set it gives player 1's buttons (game button k's name, "" when MAME gives no name or the
name is MAME's generic "P1 Button k", or when two fields disagree), the highest button index and
how many distinct buttons there are, player 1's pedals, and its analog controls. It misses ports
that come from devices (the Neo Geo control port, for one): such a set gets no names, and
merge.py keeps the generic map whenever this disagrees with -listxml.
"""
import os
import re
import sys

IDENT = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
FIELD_MACROS = {
    # macro: (index of the mask argument, type, index of a name argument or None)
    "PORT_BIT": (0, None, None),
    "PORT_BITX": (0, None, 3),
    "PORT_DIPNAME": (0, "DIPSWITCH", None),
    "PORT_DIPUNUSED": (0, "DIPSWITCH", None),
    "PORT_DIPUNUSED_DIPLOC": (0, "DIPSWITCH", None),
    "PORT_DIPUNKNOWN": (0, "DIPSWITCH", None),
    "PORT_DIPUNKNOWN_DIPLOC": (0, "DIPSWITCH", None),
    "PORT_CONFNAME": (0, "CONFIG", None),
    "PORT_SERVICE": (0, "SERVICE", None),
    "PORT_SERVICE_DIPLOC": (0, "SERVICE", None),
    "PORT_SERVICE_NO_TOGGLE": (0, "SERVICE", None),
}
ANALOG = {"IPT_DIAL", "IPT_DIAL_V", "IPT_PADDLE", "IPT_PADDLE_V", "IPT_TRACKBALL_X", "IPT_TRACKBALL_Y",
          "IPT_LIGHTGUN_X", "IPT_LIGHTGUN_Y", "IPT_AD_STICK_X", "IPT_AD_STICK_Y", "IPT_AD_STICK_Z",
          "IPT_POSITIONAL", "IPT_POSITIONAL_V", "IPT_PEDAL", "IPT_PEDAL2", "IPT_PEDAL3", "IPT_MOUSE_X",
          "IPT_MOUSE_Y"}
MAX_DEPTH = 24


def strip_comments(text):
    """The C++ without comments; string and character literals kept."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            out.append(" ")
            i = n if j < 0 else j + 2
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def read_args(text, i):
    """The arguments of a call whose "(" is at text[i]: (list of argument strings, index after ")")."""
    depth, args, cur, j, n = 0, [], [], i, len(text)
    while j < n:
        c = text[j]
        if c in "\"'":
            k = j + 1
            while k < n and text[k] != c:
                k += 2 if text[k] == "\\" else 1
            cur.append(text[j:k + 1])
            j = k + 1
            continue
        if c == "(":
            depth += 1
            if depth > 1:
                cur.append(c)
        elif c == ")":
            depth -= 1
            if depth == 0:
                args.append("".join(cur).strip())
                return args, j + 1
            cur.append(c)
        elif c == "," and depth == 1:
            args.append("".join(cur).strip())
            cur = []
        else:
            cur.append(c)
        j += 1
    return None, n


def calls(text):
    """(name, args or None) for each identifier in text, with its call arguments when it has them."""
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c in "\"'":
            k = i + 1
            while k < n and text[k] != c:
                k += 2 if text[k] == "\\" else 1
            i = k + 1
            continue
        m = IDENT.match(text, i)
        if not m or (i > 0 and (text[i - 1].isalnum() or text[i - 1] == "_")):
            i += 1
            continue
        name, j = m.group(0), m.end()
        while j < n and text[j] in " \t\r\n":
            j += 1
        if j < n and text[j] == "(":
            args, j = read_args(text, j)
            yield name, args
        else:
            yield name, None
        i = j


def string_value(arg):
    """The value of a C string literal argument (adjacent literals joined), else None."""
    parts = re.findall(r'"((?:[^"\\]|\\.)*)"', arg or "")
    if not parts or re.sub(r'"(?:[^"\\]|\\.)*"', "", arg).strip():
        return None
    return "".join(parts).replace('\\"', '"').replace("\\\\", "\\")


def int_value(arg):
    arg = (arg or "").strip()
    if not re.fullmatch(r"[0-9a-fA-FxXuUlL\s|&~()<>+]+", arg):
        return None
    try:
        return int(eval(re.sub(r"(?<=[0-9a-fA-F])[uUlL]+", "", arg), {"__builtins__": {}}, {}))  # noqa: S307
    except Exception:  # noqa: BLE001
        return None


class Source:
    """Every file's port blocks, #define macros and GAME() entries."""

    def __init__(self):
        self.blocks = {}    # name -> [(file, body)]
        self.macros = {}    # name -> [(file, params or None, body)]
        self.games = {}     # set -> (file, ports name)

    def add_file(self, rel, text):
        text = strip_comments(text)
        for m in re.finditer(r"^[ \t]*#[ \t]*define[ \t]+(\w+)(\([^)]*\))?((?:[^\n\\]|\\.)*(?:\\\n(?:[^\n\\]|\\.)*)*)",
                             text, re.M):
            body = m.group(3).replace("\\\n", " ")
            if "PORT_" not in body:
                continue
            params = None
            if m.group(2) is not None:
                params = [p.strip() for p in m.group(2)[1:-1].split(",") if p.strip()]
            self.macros.setdefault(m.group(1), []).append((rel, params, body))
        for m in re.finditer(r"\bINPUT_PORTS_START\s*\(\s*(\w+)\s*\)(.*?)\bINPUT_PORTS_END\b", text, re.S):
            self.blocks.setdefault(m.group(1), []).append((rel, m.group(2)))
        for m in re.finditer(r"(?<![\w#])GAMEL?\s*\(", text):
            args, _ = read_args(text, m.end() - 1)
            if args and len(args) >= 11:
                setname, ports = args[1].strip(), args[4].strip()
                if re.fullmatch(r"\w+", setname):
                    self.games.setdefault(setname, (rel, ports))

    @staticmethod
    def pick(entries, rel):
        """The definition seen from file rel: the same file, then its folder, then a unique one."""
        if not entries:
            return None
        for e in entries:
            if e[0] == rel:
                return e
        folder = os.path.dirname(rel)
        near = [e for e in entries if os.path.dirname(e[0]) == folder]
        if len(near) == 1:
            return near[0]
        return entries[0] if len(entries) == 1 else None


class Port:
    def __init__(self):
        self.fields = []
        self.modified = False


class Field:
    def __init__(self, mask, kind, name=None):
        self.mask, self.kind, self.name, self.player, self.cond = mask, kind, name, None, False
        self.cocktail = False   # PORT_COCKTAIL: the other side of a cocktail cabinet


class Evaluator:
    def __init__(self, src):
        self.src = src

    def run(self, ports_name, rel):
        self.ports, self.cur, self.last, self.failed = {}, None, None, False
        self.include(ports_name, rel, 0)
        return self.ports

    def include(self, name, rel, depth):
        e = self.src.pick(self.src.blocks.get(name), rel)
        if e is None or depth > MAX_DEPTH:
            self.failed = True
            return
        self.body(e[1], e[0], depth + 1)

    def body(self, text, rel, depth):
        for name, args in calls(text):
            self.statement(name, args, rel, depth)

    def statement(self, name, args, rel, depth):
        if name == "PORT_START":
            self.cur = self.ports[string_value(args[0]) if args else ""] = Port()
            self.last = None
        elif name == "PORT_MODIFY":
            tag = string_value(args[0]) if args else ""
            self.cur = self.ports.setdefault(tag, Port())
            self.cur.modified = True
            self.last = None
        elif name == "PORT_INCLUDE":
            if args:
                self.include(args[0].strip(), rel, depth)
        elif name in FIELD_MACROS:
            mi, kind, ni = FIELD_MACROS[name]
            if self.cur is None or not args or len(args) <= mi:
                return
            if kind is None:
                kind = args[2].strip() if len(args) > 2 else "?"
            f = Field(int_value(args[mi]), kind)
            if ni is not None and len(args) > ni:
                f.name = string_value(args[ni])
            if self.cur.modified and f.mask is not None:
                self.cur.fields = [g for g in self.cur.fields if g.mask is None or not (g.mask & f.mask)]
            self.cur.fields.append(f)
            self.last = f
        elif name == "PORT_NAME":
            if self.last is not None and args:
                self.last.name = string_value(args[0])
        elif name == "PORT_PLAYER":
            if self.last is not None and args:
                self.last.player = int_value(args[0])
        elif name == "PORT_CONDITION":
            if self.last is not None:
                self.last.cond = True
        elif name == "PORT_COCKTAIL":
            if self.last is not None:
                self.last.cocktail = True
        elif name.startswith("PORT_") or name.startswith("IPT_"):
            return
        else:
            e = self.src.pick(self.src.macros.get(name), rel)
            if e is None or depth > MAX_DEPTH:
                return
            _, params, mbody = e
            if params is not None:
                if args is None:
                    return
                for p, a in zip(params, args):
                    mbody = re.sub(r"(?<![\w#])#\s*%s\b" % re.escape(p), lambda _m, a=a: '"%s"' % a, mbody)
                    mbody = re.sub(r"\b%s\b" % re.escape(p), lambda _m, a=a: a, mbody)
                mbody = re.sub(r"\s*##\s*", "", mbody)
            self.body(mbody, e[0], depth + 1)


GENERIC = re.compile(r"(?i)^(?:p1\s+)?button\s*\d+$")
PLAYER_PREFIX = re.compile(r"(?i)^(?:p1|1p|player\s*1)[\s_:-]+")
OTHER_PLAYER = re.compile(r"(?i)^(?:p[2-8]|[2-8]p|player\s*[2-8])\b")


# A device's tag in front of a name ("mainpcb:Gear Up"): a driver that names the inputs of each of
# its boards writes the board's tag into PORT_NAME. The panel shows the name without it.
DEVICE_TAG = re.compile(r"^[a-z][a-z0-9_]*:(?=\S)")


def clean_name(name):
    """A button's name as the panel shows it: "P1 " and the like stripped; "" for MAME's generic one."""
    if not name:
        return ""
    name = " ".join(PLAYER_PREFIX.sub("", DEVICE_TAG.sub("", name.strip())).split())
    if not name or GENERIC.match(name) or "%p" in name:
        return ""
    return name[:40]


# Player 1's joystick, coin and start: where they are read anchors merge.py's position check
# (button_order.py), which ties another emulator's input bytes to MAME's ports.
WHERE_KINDS = {"IPT_JOYSTICK_UP": "up", "IPT_JOYSTICK_DOWN": "down", "IPT_JOYSTICK_LEFT": "left",
               "IPT_JOYSTICK_RIGHT": "right", "IPT_COIN1": "coin", "IPT_START1": "start"}


def player1(ports, bits=None):
    """Player 1's buttons {k: [names]}, pedals {type: name}, analog types, from evaluated ports. With
    bits (a dict), also where each button and P1's joystick, coin and start are read (not the
    cocktail side): bits[k] = {(port tag, mask)}, bits["up"] ..."""
    buttons, pedals, analog = {}, {}, set()
    for tag, port in ports.items():
        for f in port.fields:
            if f.player not in (None, 1):
                continue
            if f.name and OTHER_PLAYER.match(f.name.strip()):
                continue
            if bits is not None and f.kind in WHERE_KINDS and not f.cocktail:
                bits.setdefault(WHERE_KINDS[f.kind], set()).add((tag, f.mask))
            m = re.fullmatch(r"IPT_BUTTON(\d+)", f.kind)
            if m:
                buttons.setdefault(int(m.group(1)), []).append(clean_name(f.name))
                if bits is not None and not f.cocktail:
                    bits.setdefault(int(m.group(1)), set()).add((tag, f.mask))
            elif f.kind in ANALOG:
                analog.add(f.kind)
                if f.kind in ("IPT_PEDAL", "IPT_PEDAL2"):
                    pedals.setdefault(f.kind, clean_name(f.name))
    return buttons, pedals, analog


def summarise(ports):
    bits = {}
    buttons, pedals, analog = player1(ports, bits)
    labels = []
    top = max(buttons) if buttons else 0
    for k in range(1, top + 1):
        names = set(buttons.get(k, []))
        named = {n for n in names if n}
        # Two fields for one button with different names (conditions, bad includes): not sure.
        labels.append(named.pop() if len(named) == 1 else "")
    # Where MAME reads each button (port tag, mask), and P1's joystick, coin and start: merge.py's
    # position checks (FinalBurn Neo's names, Thimsy's names under another core), never shipped.
    return {"highest": top, "count": len(buttons), "labels": labels, "pedals": pedals,
            "analog": sorted(analog),
            "bits": {k: sorted(v, key=lambda tm: (tm[0], tm[1] or 0)) for k, v in bits.items()}}


def scan(src_root, sets=None):
    """{set: summary} for every GAME()/GAMEL() under src_root/src/mame whose ports could be read."""
    src = Source()
    base = os.path.join(src_root, "src", "mame")
    for dirpath, _, files in os.walk(base):
        for fn in sorted(files):
            if fn.endswith((".cpp", ".h", ".ipp", ".hxx")):
                path = os.path.join(dirpath, fn)
                with open(path, encoding="utf-8", errors="replace") as f:
                    src.add_file(os.path.relpath(path, base).replace(os.sep, "/"), f.read())
    ev = Evaluator(src)
    out = {}
    for name, (rel, ports_name) in src.games.items():
        if sets is not None and name not in sets:
            continue
        if not re.fullmatch(r"\w+", ports_name) or ports_name == "0":
            continue
        ports = ev.run(ports_name, rel)
        if ev.failed:
            continue
        out[name] = summarise(ports)
    return out


def default_names(inpttype_text):
    """MAME's default names for player 1's buttons (inpttype.ipp), e.g. {"BUTTON1": "%p Button 1"}."""
    out = {}
    for m in re.finditer(r'INPUT_PORT_DIGITAL_TYPE\(\s*1\s*,\s*PLAYER1\s*,\s*(BUTTON\d+)\s*,\s*N_p\("[^"]*",\s*"([^"]*)"',
                         inpttype_text):
        out[m.group(1)] = m.group(2)
    return out


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if not argv:
        sys.exit(__doc__.split("\n\n")[1])
    res = scan(argv[0], set(argv[1:]) or None)
    for name in sorted(res):
        r = res[name]
        print("%s\t%d/%d\t%s\t%s" % (name, r["highest"], r["count"], "|".join(r["labels"]),
                                     ";".join("%s=%s" % kv for kv in sorted(r["pedals"].items()))))


if __name__ == "__main__":
    main()
