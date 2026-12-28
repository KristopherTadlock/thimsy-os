#!/usr/bin/env python3
"""Makes the table of hid-generic pads in DirectInput's order (nano/NanoPadStandard.h's kDirectInputPads).

A pad with no kernel driver of its own numbers its buttons as its maker chose. Most PlayStation and Switch
pads of other makers number them left, bottom, right, top, L1, R1, L2, R2, Select, Start, L3, R3. Which pads
do is read from two places, one line for each id:

- the Linux lines of SDL_GameControllerDB (--db, a gamecontrollerdb.txt): x:b0, a:b1, b:b2, y:b3, and no other
  button of the line where the order does not have it (a trigger or a stick click given as an axis is none);
- AOSP's key layouts (--layouts, a folder of Vendor_*_Product_*.kl): 304 BUTTON_X, 305 BUTTON_A, 306 BUTTON_B,
  307 BUTTON_Y.

Left out, each with its reason on stderr: an id a driver of the kernel claims (--kernel, a source tree: its
drivers/hid id tables and xpad.c's, but for NOT_BUILT), an id whose lines do not agree, and Sony's, Nintendo's and 8BitDo's pads
(hidGenericCodes has them by themselves).

    python3 -B tools/nano-tree/directinput_pads.py --db gamecontrollerdb.txt --kernel linux-7.3.5 \\
        --layouts keylayouts --lines nano/test/fixtures/padcodes/directinput.txt

prints the table's rows and writes the lines that prove them, which the tests read. Run by hand: no build
runs it.
"""
from __future__ import annotations

import argparse
import glob
import os
import re
import sys

ORDER = {"x": "b0", "a": "b1", "b": "b2", "y": "b3", "leftshoulder": "b4", "rightshoulder": "b5",
         "lefttrigger": "b6", "righttrigger": "b7", "back": "b8", "start": "b9", "leftstick": "b10",
         "rightstick": "b11"}
FACES = ("a", "b", "x", "y")
# hidGenericCodes has these makers' pads by themselves. 8000:1002 is 8BitDo's NES30 with a made-up id.
MAKERS = {0x054C: "Sony", 0x057E: "Nintendo", 0x2DC8: "8BitDo"}
IDS = {(0x8000, 0x1002): "8BitDo"}
# The F710 is claimed by hid-lg.c, which adds rumble and leaves the buttons as they are: padCodesFor asks this
# table for it too.
BUTTONS_LEFT_ALONE = {(0x046D, 0xC219)}
# Drivers our images do not build (linux/gpl/generated/rk3566/linux/config, linux/board's fragments), so hid-generic
# has their pads. Bigben's 146b:0902: the maker's descriptor at the top of the file is a Game Pad's, buttons 1 to
# 13. A kernel with the driver renumbers them as gamepad.rst has them, and padCodesFor then goes by its name.
NOT_BUILT = {"hid-bigbenff.c"}


def read(path):
    with open(path, encoding="utf-8", errors="replace") as fh:
        return fh.read()


def sdl_lines(path):
    """[(vendor, product, fields, line)] of the Linux lines whose GUID has the ids; fields: {name: [values]}, for
    some lines name a button twice."""
    out = []
    for line in read(path).splitlines():
        parts = line.strip().split(",")
        if "platform:Linux" not in parts or not re.fullmatch(r"[0-9a-f]{32}", parts[0]):
            continue
        g = bytes.fromhex(parts[0])
        if g[6:8] != b"\0\0" or g[10:12] != b"\0\0":
            continue  # a name's letters, no ids
        fields = {}
        for name, value in (p.split(":", 1) for p in parts[2:] if ":" in p):
            fields.setdefault(name, []).append(value)
        out.append((g[4] | g[5] << 8, g[8] | g[9] << 8, fields, line.strip()))
    return out


def misfit(fields):
    """The first button of a line that is not where the order has it; "" when they all are."""
    for name, button in ORDER.items():
        got = [v for v in fields.get(name, []) if re.fullmatch(r"b\d+", v)]
        if button not in got and (got or name in FACES):
            return "%s:%s" % (name, ",".join(got))
    # Of six axes, core/Merger.cpp's mergedRoutes gives this family a3 and a4 (ABS_RX, ABS_RY) as triggers.
    if fields.get("rightx") == ["a3"] and fields.get("righty") == ["a4"] and any(
            v.endswith("a5") for values in fields.values() for v in values):
        return "the right stick on a3 and a4 of six"
    return ""


def layout_ids(folder):
    """{id: file} of the key layouts in this order."""
    out = {}
    for path in sorted(glob.glob(os.path.join(folder, "Vendor_*_Product_*.kl"))):
        m = re.fullmatch(r"Vendor_([0-9a-f]{4})_Product_([0-9a-f]{4})\.kl", os.path.basename(path))
        if not m:
            continue
        keys = {int(k, 0): v for k, v in re.findall(r"^key\s+(0x[0-9a-fA-F]+|\d+)\s+(\w+)", read(path), re.M)}
        if [keys.get(c) for c in range(304, 308)] == ["BUTTON_X", "BUTTON_A", "BUTTON_B", "BUTTON_Y"]:
            out[(int(m.group(1), 16), int(m.group(2), 16))] = os.path.basename(path)
    return out


def kernel_claims(root):
    """{(vendor, product or -1 for all): {source files}} of the kernel's HID drivers and xpad.c."""
    hid = os.path.join(root, "drivers", "hid")
    files = [f for f in sorted(glob.glob(os.path.join(hid, "*.c")))
             if os.path.basename(f) not in NOT_BUILT | {"hid-quirks.c"}]
    defines = {"HID_ANY_ID": -1}
    texts = {}
    for f in [os.path.join(hid, "hid-ids.h")] + files:
        texts[f] = re.sub(r"/\*.*?\*/", " ", read(f), flags=re.S)
        for name, value in re.findall(r"^\s*#define\s+(\w+)\s+(0x[0-9a-fA-F]+)\b", texts[f], re.M):
            defines.setdefault(name, int(value, 16))

    def number(word):
        return int(word, 16) if re.fullmatch(r"0x[0-9a-fA-F]+", word) else defines.get(word)

    claims = {}
    for f in files:
        for args in re.findall(r"\bHID_(?:USB_|BLUETOOTH_|I2C_)?DEVICE\s*\(([^()]*)\)", texts[f]):
            vendor, product = [number(a.strip()) for a in args.split(",")][-2:]
            if vendor is not None and product is not None:
                claims.setdefault((vendor, product), set()).add(os.path.basename(f))
    xpad = read(os.path.join(root, "drivers", "input", "joystick", "xpad.c"))
    for vendor, product in re.findall(r"\{\s*0x([0-9a-f]{4}),\s*0x([0-9a-f]{4})\s*,", xpad):
        claims.setdefault((int(vendor, 16), int(product, 16)), set()).add("xpad.c")
    return claims


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--db", required=True)
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--layouts", required=True)
    ap.add_argument("--lines", required=True, help="the file of proof lines to write")
    args = ap.parse_args()
    claims = kernel_claims(args.kernel)
    layouts = layout_ids(args.layouts)
    lines = {}
    for vendor, product, fields, line in sdl_lines(args.db):
        lines.setdefault((vendor, product), []).append((fields, line))
    table, proof = [], []
    for ident in sorted(set(lines) | set(layouts)):
        in_order = [r for r in lines.get(ident, []) if all(r[0].get(k) == [ORDER[k]] for k in FACES)]
        if not in_order and ident not in layouts:
            continue
        name = "%04x:%04x" % ident
        what = in_order[0][1].split(",")[1] if in_order else layouts[ident]
        claimed = claims.get(ident, set()) | claims.get((ident[0], -1), set())
        maker = MAKERS.get(ident[0]) or IDS.get(ident)
        bad = [m for m in (misfit(f) for f, _ in lines.get(ident, [])) if m]
        why = ("%s's" % maker if maker else
               "claimed by " + ", ".join(sorted(claimed)) if claimed and ident not in BUTTONS_LEFT_ALONE else
               "another order: " + bad[0] if bad else "")
        if why:
            print("left out %s %s: %s" % (name, what, why), file=sys.stderr)
            continue
        table.append(ident)
        proof += [line for _, line in lines.get(ident, [])]
        if ident in layouts:
            proof.append("%04x:%04x %s" % (*ident, layouts[ident]))
    print("%d pads" % len(table), file=sys.stderr)
    for i in range(0, len(table), 8):
        print("    " + " ".join("0x%04x%04x," % ident for ident in table[i:i + 8]))
    with open(args.lines, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("# The proof of each id of nano/NanoPadStandard.h's kDirectInputPads, written with it by\n"
                 "# tools/nano-tree/directinput_pads.py: the Linux lines SDL_GameControllerDB has for the id (zlib\n"
                 "# licence, github.com/gabomdq/SDL_GameControllerDB; the copy PPSSPP 1.19.2 ships, of 2025-06-15), or\n"
                 "# the id and its key layout in AOSP. Read by NanoPadStandard_test and test_padcodes.py.\n")
        fh.write("\n".join(proof) + "\n")


if __name__ == "__main__":
    main()
