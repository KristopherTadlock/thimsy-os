#!/usr/bin/env python3
"""libretro MAME's per-game button profiles (Input_Binding in src/osd/modules/input/input_retro.cpp)
as data (arcade_controls_plan.md §2.2).

usage: mame_profiles.py INPUT_RETRO_CPP > profiles.json

Input_Binding first resets button_mapping[0..5] to B, A, Y, X, L, R, then runs an if / else-if
chain in source order; the first branch whose test matches sets some of button_mapping[0..5]. A
test is a list of !core_stricmp(machine.system().name, "x") / .parent, "x") terms (case-blind, by
the set's name or its driver parent), or core_filename_extract_base(source, true) == "neogeo".
Game buttons 7 and 8 are L3 and R3 whatever the profile (the BUTTON7 / BUTTON8 items); there is
no button 9 or above. The profiles apply only with mame_buttons_profiles = enabled; with it off
every game has the reset mapping.

The output: {"default": [ids...], "branches": [{"line", "names", "sources", "map"}...]} where map
is the 6 RetroPad ids for game buttons 1-6. Data only: the C++ is read as text, never built.
"""
import json
import re
import sys

RETROPAD = {"B": "b", "A": "a", "Y": "y", "X": "x", "L": "l", "R": "r", "L2": "l2", "R2": "r2",
            "L3": "l3", "R3": "r3", "SELECT": "select", "START": "start"}
FIXED_EXTRA = ["l3", "r3"]   # game buttons 7 and 8


class ProfileError(ValueError):
    pass


def _body(text):
    m = re.search(r"\bvoid\s+Input_Binding\s*\([^)]*\)\s*\{", text)
    if not m:
        raise ProfileError("no Input_Binding function")
    depth, i = 1, m.end()
    while i < len(text) and depth:
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
        i += 1
    if depth:
        raise ProfileError("Input_Binding is not closed")
    return text[m.end():i - 1], text.count("\n", 0, m.end()) + 1


def _strip_comments(s):
    s = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group().count("\n"), s, flags=re.S)
    return re.sub(r"//[^\n]*", "", s)


ASSIGN = re.compile(r"button_mapping\[(\d)\]\s*=\s*RETROPAD_(\w+)\s*;")


def parse(text):
    body, first_line = _body(text)
    body = _strip_comments(body)
    # The reset: the assignments before the first if.
    first_if = re.search(r"\bif\s*\(", body)
    if not first_if:
        raise ProfileError("Input_Binding has no profile chain")
    default = ["b", "a", "y", "x", "l", "r"]
    for m in ASSIGN.finditer(body[:first_if.start()]):
        default[int(m.group(1))] = _pad(m.group(2))
    branches = []
    pos = first_if.start()
    expect_if = True
    while True:
        m = re.compile(r"\s*(else\s+)?if\s*\(").match(body, pos)
        if not m:
            break
        if not expect_if and not m.group(1):
            break   # a second, separate if: not part of the chain
        cond_start = m.end()
        depth, i = 1, cond_start
        while i < len(body) and depth:
            depth += {"(": 1, ")": -1}.get(body[i], 0)
            i += 1
        cond = body[cond_start:i - 1]
        brace = re.compile(r"\s*\{").match(body, i)
        if not brace:
            raise ProfileError("a profile branch without braces at line %d" % (first_line + body.count("\n", 0, i)))
        depth, j = 1, brace.end()
        while j < len(body) and depth:
            depth += {"{": 1, "}": -1}.get(body[j], 0)
            j += 1
        block = body[brace.end():j - 1]
        names = [n.lower() for _, n in re.findall(r"core_stricmp\s*\(\s*machine\.system\(\)\.(name|parent)\s*,\s*\"([^\"]+)\"\s*\)", cond)]
        sources = re.findall(r"core_filename_extract_base\s*\([^;]*?\)\s*==\s*\"([^\"]+)\"", cond)
        leftover = re.sub(r"!?\s*core_stricmp\s*\([^()]*\(\)[^()]*\)", "", cond)
        leftover = re.sub(r"core_filename_extract_base\s*\((?:[^()]|\([^()]*\))*\)\s*==\s*\"[^\"]+\"", "", leftover)
        if re.sub(r"[\s|]", "", leftover):
            raise ProfileError("a profile test this parser does not know: %r" % cond.strip()[:120])
        mapping = list(default)
        for a in ASSIGN.finditer(block):
            mapping[int(a.group(1))] = _pad(a.group(2))
        branches.append({"line": first_line + body.count("\n", 0, m.start()) + 1, "names": names,
                         "sources": sources, "map": mapping})
        pos = j
        expect_if = False
    if not branches:
        raise ProfileError("no profile branches")
    return {"default": default, "branches": branches}


def _pad(name):
    if name not in RETROPAD:
        raise ProfileError("unknown RetroPad id RETROPAD_%s" % name)
    return RETROPAD[name]


def profile_for(profiles, name, parent, source_base):
    """The 6 RetroPad ids of game buttons 1-6 with profiles on: the first branch that matches."""
    for b in profiles["branches"]:
        if name in b["names"] or (parent and parent in b["names"]) or source_base in b["sources"]:
            return b["map"]
    return profiles["default"]


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with open(sys.argv[1], encoding="utf-8", errors="replace") as f:
        json.dump(parse(f.read()), sys.stdout, indent=1)
    print()


if __name__ == "__main__":
    main()
