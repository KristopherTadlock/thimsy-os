#!/usr/bin/env python3
"""MAME's own button names per set, from the drivers' INPUT_PORTS blocks (arcade_controls_plan.md §9).

usage: mame_portnames.py MAME_SRC [set ...]     prints what it finds (a check by hand)

MAME_SRC is a checkout of mamedev/mame at the tag of the shipped MAME (fetch_sources.sh fetches
src/mame/** and src/emu/inpttype.ipp of mame0289). Nothing is compiled or run: the C++ is read as
text. The parser knows the port macros (PORT_START, PORT_INCLUDE, PORT_MODIFY, PORT_BIT, PORT_NAME,
PORT_PLAYER, the dip switch and service fields that take bits away from a button), expands the
drivers' own #define macros that make fields, by themselves or through other macros (konamipt.h), and
ties each GAME() / GAMEL() to its ports. Of the preprocessor's conditions it judges "#if 0" and "#if 1".

For every set it gives player 1's buttons (game button k's name, "" when MAME gives no name or the
name is MAME's generic "P1 Button k", or when two fields disagree), the highest button index and
how many distinct buttons there are, player 1's first two pedals (libretro MAME puts no third on the
pad), and its analog controls. A set with a field it cannot read is left out, with the reason in the
report: half a panel would look like a whole one. What it cannot notice is what is not under src/mame:
ports that come from devices (the Neo Geo control port, for one) and macros defined elsewhere. merge.py
keeps the generic map whenever this disagrees with -listxml.
"""
import collections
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


# A number with C++'s digit separators: the ' in 384'000 opens no character literal.
NUMBER = re.compile(r"\d(?:'?[\w.])*")
CONDITION = re.compile(r"[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)\b(.*)")


def drop_dead(text):
    """The text without what "#if 0" and "#if 1" leave out. Every branch of another condition stays."""
    out, stack = [], []     # stack: "read", "dead" (a later branch may be read), "done" (none will), "any"
    for line in text.split("\n"):
        m = CONDITION.match(line)
        if not m:
            out.append("" if "dead" in stack or "done" in stack else line)
            continue
        out.append("")
        word = m.group(1)
        if word.startswith("if"):
            stack.append({"0": "dead", "1": "read"}.get(m.group(2).strip(), "any") if word == "if" else "any")
        elif stack and word == "endif":
            stack.pop()
        elif stack:
            stack[-1] = {"read": "done", "dead": "read" if word == "else" else "any"}.get(stack[-1], stack[-1])
    return "\n".join(out)


def strip_comments(text):
    """The C++ without comments and without dead code (drop_dead); string and character literals kept."""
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
        elif c.isdigit() and not (i and (text[i - 1].isalnum() or text[i - 1] == "_")):
            number = NUMBER.match(text, i).group(0)
            out.append(number)
            i += len(number)
        else:
            out.append(c)
            i += 1
    return drop_dead("".join(out))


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


TOKEN = re.compile(r'"(?:[^"\\]|\\.)*"|##|#\s*([A-Za-z_]\w*)|\b[A-Za-z_]\w*')


def substitute(body, params, args):
    """A macro's body with its arguments, as C puts them in: "#p" as a string, "##" joins, and nothing
    is replaced inside a string literal."""
    to = dict(zip(params, args))

    def one(m):
        if m.group(1) in to:
            return '"%s"' % to[m.group(1)]
        return to.get(m.group(0), m.group(0))
    return re.sub(r"\s*##\s*", "", TOKEN.sub(one, body))


class Unread(Exception):
    """Something in a set's ports that cannot be read: the set is left out."""


class Source:
    """Every file's port blocks, #define macros and GAME() entries."""

    def __init__(self):
        self.blocks = {}    # name -> [(file, body)]
        self.macros = {}    # name -> [(file, params or None, body)]
        self.games = {}     # set -> (file, ports name)
        self.fields = {}    # macro name -> makes_fields' answer
        self.several = {}   # (macro, file that uses it) -> how many definitions it could be (settle)
        self.choice = {}    # the same key -> which of them expand takes, the first when not named

    def add_macros(self, rel, text):
        for m in re.finditer(r"^[ \t]*#[ \t]*define[ \t]+(\w+)(\([^)]*\))?((?:[^\n\\]|\\.)*(?:\\\n(?:[^\n\\]|\\.)*)*)",
                             text, re.M):
            body = m.group(3).replace("\\\n", " ")
            params = None
            if m.group(2) is not None:
                params = [p.strip() for p in m.group(2)[1:-1].split(",") if p.strip()]
            self.macros.setdefault(m.group(1), []).append((rel, params, body))

    def makes_fields(self, name):
        """Whether name is a macro that makes port fields, by itself or through the macros in its body."""
        if name not in self.fields:
            self.fields[name] = False   # a macro that names itself
            words = {w for e in self.macros.get(name, ()) for w in IDENT.findall(e[2])}
            self.fields[name] = any(w.startswith(("PORT_", "IPT_")) or self.makes_fields(w) for w in words)
        return self.fields[name]

    def expand(self, name, args, rel):
        """(text, file) of the macro as a port block in file rel uses it, None when it makes no fields.
        When several differ and which one the compiler sees is not known, settle has them all tried."""
        if not self.makes_fields(name):
            return None
        entries = self.macros[name]
        if not any(e[0] == rel for e in entries):
            # A macro of another file is seen only when that file is included: a header's, if there is one.
            entries = [e for e in entries if not e[0].endswith((".c", ".cpp"))] or entries
        entries = self.seen_from(entries, rel)
        if len(entries) > 1:
            self.several[name, rel] = len(entries)
        file, params, body = entries[self.choice.get((name, rel), 0)]
        if params is None:
            return body, file
        return None if args is None else (substitute(body, params, args), file)

    def settle(self, read):
        """read()'s answer for one set, when it stays the same whichever definition of a macro counts (a
        dip switch's, say), tried one macro at a time; Unread when it does not."""
        self.several, self.choice = {}, {}
        res = read()
        for key, n in list(self.several.items()):
            for i in range(1, n):
                self.choice = {key: i}
                if read() != res:
                    raise Unread("several different macros " + key[0])
        return res

    def type_words(self, text, rel, depth=0):
        """The words of a field's type ("IPT_BUTTON1"), with the drivers' own macros filled in."""
        if depth > MAX_DEPTH:
            raise Unread("macros that never end")
        words = set()
        for name, args in calls(text):
            e = self.expand(name, args, rel)
            words |= {name} if e is None else self.type_words(e[0], e[1], depth + 1)
        return words

    def add_file(self, rel, text):
        text = strip_comments(text)
        self.add_macros(rel, text)
        for m in re.finditer(r"\bINPUT_PORTS_START\s*\(\s*(\w+)\s*\)(.*?)\bINPUT_PORTS_END\b", text, re.S):
            self.blocks.setdefault(m.group(1), []).append((rel, m.group(2)))
        for m in re.finditer(r"(?<![\w#])GAMEL?\s*\(", text):
            args, _ = read_args(text, m.end() - 1)
            if args and len(args) >= 11:
                setname, ports = args[1].strip(), args[4].strip()
                if re.fullmatch(r"\w+", setname):
                    self.games.setdefault(setname, (rel, ports))

    @staticmethod
    def seen_from(entries, rel):
        """The definitions file rel may see: the same file's, else its folder's, else all; equal ones once."""
        folder = os.path.dirname(rel)
        group = ([e for e in entries if e[0] == rel]
                 or [e for e in entries if os.path.dirname(e[0]) == folder] or entries)
        return [e for i, e in enumerate(group) if all(e[1:] != g[1:] for g in group[:i])]


class Port:
    def __init__(self):
        self.fields = []
        self.modified = False


class Field:
    def __init__(self, mask, kind, name=None):
        self.mask, self.kind, self.name, self.player = mask, kind, name, 1


class Evaluator:
    def __init__(self, src):
        self.src = src

    def run(self, ports_name, rel):
        """{tag: Port} of a set's ports; Unread when a part of them cannot be read."""
        self.ports, self.cur, self.last = {}, None, None
        self.include(ports_name, rel, 0)
        return self.ports

    def include(self, name, rel, depth):
        found = self.src.seen_from(self.src.blocks.get(name, ()), rel)
        if len(found) != 1:
            raise Unread("%s ports %s" % ("several different" if found else "no", name))
        self.body(found[0][1], found[0][0], depth + 1)

    @staticmethod
    def tag(args):
        tag = string_value(args[0]) if args else ""
        if tag is None:
            raise Unread("a port tag that is no text: " + args[0])
        return tag

    def body(self, text, rel, depth):
        if depth > MAX_DEPTH:
            raise Unread("ports or macros that never end")
        for name, args in calls(text):
            self.statement(name, args, rel, depth)

    def statement(self, name, args, rel, depth):
        if name == "PORT_START":
            self.cur = self.ports[self.tag(args)] = Port()
            self.last = None
        elif name == "PORT_MODIFY":
            self.cur = self.ports.setdefault(self.tag(args), Port())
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
                words = self.src.type_words(args[2] if len(args) > 2 else "", rel)
                kind = words.pop() if len(words) == 1 else ""
                if not kind.startswith("IPT_"):
                    raise Unread("a field of an unknown type: " + ", ".join(args[2:3]))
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
                if self.last.player is None:
                    raise Unread("a player that is no number: " + args[0])
        elif name == "PORT_COCKTAIL":
            if self.last is not None:
                self.last.player = 2    # the other side of a cocktail cabinet, as in MAME
        else:   # a driver's own macro, whatever its name, or a port macro that changes nothing here
            e = self.src.expand(name, args, rel)
            if e is not None:
                self.body(e[0], e[1], depth + 1)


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
    """Player 1's buttons {k: [names]}, pedals {type: [names]}, analog types, from evaluated ports. With
    bits (a dict), also where each button and P1's joystick, coin and start are read:
    bits[k] = {(port tag, mask)}, bits["up"] ..."""
    buttons, pedals, analog = {}, {}, set()
    for tag, port in ports.items():
        for f in port.fields:
            if f.player != 1:
                continue
            if f.name and OTHER_PLAYER.match(f.name.strip()):
                continue
            if bits is not None and f.kind in WHERE_KINDS:
                bits.setdefault(WHERE_KINDS[f.kind], set()).add((tag, f.mask))
            m = re.fullmatch(r"IPT_BUTTON(\d+)", f.kind)
            if m:
                buttons.setdefault(int(m.group(1)), []).append(clean_name(f.name))
                if bits is not None:
                    bits.setdefault(int(m.group(1)), set()).add((tag, f.mask))
            elif f.kind in ANALOG:
                analog.add(f.kind)
                if f.kind in ("IPT_PEDAL", "IPT_PEDAL2"):
                    pedals.setdefault(f.kind, []).append(clean_name(f.name))
    return buttons, pedals, analog


def one_name(names):
    """The name the fields of one control agree on, "" for none or for different ones (conditions)."""
    named = {n for n in names if n}
    return named.pop() if len(named) == 1 else ""


def summarise(ports):
    bits = {}
    buttons, pedals, analog = player1(ports, bits)
    top = max(buttons) if buttons else 0
    labels = [one_name(buttons.get(k, ())) for k in range(1, top + 1)]
    # Where MAME reads each button (port tag, mask), and P1's joystick, coin and start: merge.py's
    # position checks (FinalBurn Neo's names, Thimsy's names under another core), never shipped.
    return {"highest": top, "count": len(buttons), "labels": labels,
            "pedals": {k: one_name(v) for k, v in pedals.items()},
            "analog": sorted(analog),
            "bits": {k: sorted(v, key=lambda tm: (tm[0], tm[1] or 0)) for k, v in bits.items()}}


def scan(src_root, sets=None, report=None):
    """{set: summary} for every GAME()/GAMEL() under src_root/src/mame whose ports could be read; report
    (a Counter) gets the reasons for the others."""
    src = Source()
    base = os.path.join(src_root, "src", "mame")
    for dirpath, dirs, files in os.walk(base):
        dirs.sort()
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
        try:
            out[name] = src.settle(lambda: summarise(ev.run(ports_name, rel)))
        except Unread as e:
            if report is not None:
                report["MAME's ports not read: %s" % e] += 1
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
    report = collections.Counter()
    res = scan(argv[0], set(argv[1:]) or None, report)
    for name in sorted(res):
        r = res[name]
        print("%s\t%d/%d\t%s\t%s" % (name, r["highest"], r["count"], "|".join(r["labels"]),
                                     ";".join("%s=%s" % kv for kv in sorted(r["pedals"].items()))))
    for name in sorted(set(argv[1:]) - set(res)):
        print("%s\tnot read" % name)
    for key in sorted(report):
        print("%s: %d" % (key, report[key]), file=sys.stderr)


if __name__ == "__main__":
    main()
