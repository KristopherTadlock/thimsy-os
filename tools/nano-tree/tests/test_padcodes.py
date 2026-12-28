"""The drivers' button codes by position (docs/linux/controls.md 5.1; the owner's OA-76 Q10), checked
before any build runs the C++.

nano/NanoPadStandard.h holds one table of codes per family (gamepad.rst's Standard, xpad's XInput, the
Xbox One S pad's first Bluetooth firmware, the hid-generic pads numbered by a Nintendo print or in
DirectInput's order) and padCodesFor, which picks a pad's family. thimsy-padd's
hotkey layer and every player's pads, and Nano's NanoAbxy.h, read every pad's top and left buttons by
it. Its shared rows, nano/test/fixtures/padcodes/drivers.json, are run by Nano's NanoPadStandard_test
and padd's shared_cases_test. This file checks what those cannot while builds are paused (OA-36):

- every row's codes are its driver's, written here in the drivers' own form (xpad_common_btn and the
  packet bits, hid-playstation's ps_gamepad_buttons, hid-nintendo's procon mappings, hid-sony's
  sixaxis_keymap, hid-input's numbering), and the keycodes AOSP 14's key layouts give those codes (the layouts' own lines);
- every row's SDL fields resolve, through SDL's Linux button numbering, to the codes the row gives
  (SDL_GameControllerDB's lines for those GUIDs, read 2026-12-01);
- the header's tables and padCodesFor say what the rows say (the rule written out once more here);
- every id of the header's kDirectInputPads has a line of its own that proves it
  (nano/test/fixtures/padcodes/directinput.txt, which tools/nano-tree/directinput_pads.py writes);
- padd and Nano use the families where they read codes (the hotkey layer, the routes of
  every player's pads, the tap's pad record, NanoAbxy's reading).

Fork-only: it never gates an Android build. Run with

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_padcodes.py
"""
from __future__ import annotations

import json
import os
import re
import unittest

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
NANO = os.path.join(ROOT, "nano")
PADD = os.path.join(ROOT, "linux", "src", "thimsy-padd")
HEADER = os.path.join(NANO, "NanoPadStandard.h")
ABXY = os.path.join(NANO, "NanoAbxy.h")
ROWS = os.path.join(NANO, "test", "fixtures", "padcodes", "drivers.json")
DIRECTINPUT = os.path.join(NANO, "test", "fixtures", "padcodes", "directinput.txt")


def read(path):
    with open(path, "r", encoding="utf-8") as fh:
        return fh.read()


# linux/input-event-codes.h.
CODES = {
    "BTN_A": 0x130, "BTN_SOUTH": 0x130, "BTN_B": 0x131, "BTN_EAST": 0x131, "BTN_C": 0x132,
    "BTN_X": 0x133, "BTN_NORTH": 0x133, "BTN_Y": 0x134, "BTN_WEST": 0x134, "BTN_Z": 0x135,
    "BTN_TL": 0x136, "BTN_TR": 0x137, "BTN_TL2": 0x138, "BTN_TR2": 0x139, "BTN_SELECT": 0x13a,
    "BTN_START": 0x13b, "BTN_MODE": 0x13c, "BTN_THUMBL": 0x13d, "BTN_THUMBR": 0x13e,
    "KEY_MENU": 139, "KEY_BACK": 158, "KEY_HOMEPAGE": 172,
}

# Each print's letters by position (the pads' own faces).
XBOX_PRINT = {"A": "South", "B": "East", "X": "West", "Y": "North"}
PLAYSTATION_PRINT = {"Cross": "South", "Circle": "East", "Square": "West", "Triangle": "North"}
NINTENDO_PRINT = {"B": "South", "A": "East", "Y": "West", "X": "North"}

# The drivers (torvalds/linux master, read 2026-12-01), in their own form: which code each printed
# face button gets.
# xpad.c: xpad_common_btn = {BTN_A, BTN_B, BTN_X, BTN_Y, ...}; xpad360_process_packet
# "input_report_key(dev, BTN_X, data[3] & BIT(6))" for the X button, BTN_Y for Y.
KERNEL_XPAD = {"A": "BTN_A", "B": "BTN_B", "X": "BTN_X", "Y": "BTN_Y"}
# hid-playstation.c: ps_gamepad_buttons (DualSense, DualShock 4).
KERNEL_PLAYSTATION = {"Cross": "BTN_SOUTH", "Circle": "BTN_EAST", "Square": "BTN_WEST", "Triangle": "BTN_NORTH"}
# hid-nintendo.c: procon_button_mappings.
KERNEL_NINTENDO = {"A": "BTN_EAST", "B": "BTN_SOUTH", "X": "BTN_NORTH", "Y": "BTN_WEST"}
# hid-sony.c: sixaxis_keymap [0x0d] to [0x10].
KERNEL_SONY = {"Triangle": "BTN_NORTH", "Circle": "BTN_EAST", "Cross": "BTN_SOUTH", "Square": "BTN_WEST"}
# hid-input.c, for a pad hid-generic drives: button n is BTN_GAMEPAD + n - 1. Most makers number A 1, B 2, X 4
# and Y 5 (Generic.kl's BUTTON_A, _B, _X, _Y), by an Xbox print or, 8BitDo's SN30 Pro, a Nintendo one.
KERNEL_HID_INPUT = {"A": "BTN_A", "B": "BTN_B", "X": "BTN_X", "Y": "BTN_Y"}
# The same with the buttons numbered from the left one round to the top (HORIPAD S, Razer Raiju Ultimate).
# hid-lg.c (the F710 on D) and hid-betopff.c map no button; hid-samsung.c maps button 1 to BTN_A, 2 to BTN_B, 4 to
# BTN_X and 5 to BTN_Y, as hid-input.c does.
KERNEL_HID_DIRECTINPUT = {"X": "BTN_A", "A": "BTN_B", "B": "BTN_C", "Y": "BTN_X"}

DRIVER_FACES = {
    "xpad": (KERNEL_XPAD, XBOX_PRINT),
    ("hid-generic", "XInput"): (KERNEL_HID_INPUT, XBOX_PRINT),
    ("hid-generic", "NintendoPrint"): (KERNEL_HID_INPUT, NINTENDO_PRINT),
    ("hid-generic", "DirectInput"): (KERNEL_HID_DIRECTINPUT, XBOX_PRINT),
    "logitech": (KERNEL_HID_DIRECTINPUT, XBOX_PRINT),
    "betop": (KERNEL_HID_INPUT, XBOX_PRINT),
    "samsung": (KERNEL_HID_INPUT, XBOX_PRINT),
    "playstation": (KERNEL_PLAYSTATION, PLAYSTATION_PRINT),
    "nintendo": (KERNEL_NINTENDO, NINTENDO_PRINT),
    "sony": (KERNEL_SONY, PLAYSTATION_PRINT),
}

# AOSP 14's key layouts (platform/frameworks/base, android14-release, data/keyboards), their key lines.
KL = {
    "Generic.kl": """
key 304   BUTTON_A
key 305   BUTTON_B
key 306   BUTTON_C
key 307   BUTTON_X
key 308   BUTTON_Y
key 309   BUTTON_Z
key 310   BUTTON_L1
key 311   BUTTON_R1
key 312   BUTTON_L2
key 313   BUTTON_R2
key 314   BUTTON_SELECT
key 315   BUTTON_START
key 316   BUTTON_MODE
key 317   BUTTON_THUMBL
key 318   BUTTON_THUMBR
""",
    "Vendor_045e_Product_028e.kl": """
key 304   BUTTON_A
key 305   BUTTON_B
key 307   BUTTON_X
key 308   BUTTON_Y
key 310   BUTTON_L1
key 311   BUTTON_R1
key 317   BUTTON_THUMBL
key 318   BUTTON_THUMBR
key 314   BUTTON_SELECT
key 316   BUTTON_MODE
key 315   BUTTON_START
""",
    "Vendor_045e_Product_02fd.kl": """
key 304   BUTTON_A
key 305   BUTTON_B
key 307   BUTTON_X
key 308   BUTTON_Y
key 310   BUTTON_L1
key 311   BUTTON_R1
key 317   BUTTON_THUMBL
key 318   BUTTON_THUMBR
key 158   BUTTON_SELECT
key 315   BUTTON_START
key 172   BUTTON_MODE
key 316   BUTTON_MODE
""",
    "Vendor_045e_Product_02e0.kl": """
key 0x132    BUTTON_X
key 0x130    BUTTON_A
key 0x131    BUTTON_B
key 0x133    BUTTON_Y
key 0x134    BUTTON_L1
key 0x135    BUTTON_R1
key 0x138    BUTTON_THUMBL
key 0x139    BUTTON_THUMBR
key 0x136    BUTTON_SELECT
key 0x137    BUTTON_START
key 0x8b    BUTTON_MODE
""",
    "Vendor_054c_Product_0ce6.kl": """
key 0x134   BUTTON_X
key 0x130   BUTTON_A
key 0x131   BUTTON_B
key 0x133   BUTTON_Y
key 0x136   BUTTON_L1
key 0x137   BUTTON_R1
key 0x138   BUTTON_L2
key 0x139   BUTTON_R2
key 0x13d   BUTTON_THUMBL
key 0x13e   BUTTON_THUMBR
key 0x13a   BUTTON_SELECT
key 0x13b   BUTTON_START
key 0x13c   BUTTON_MODE
""",
    "Vendor_054c_Product_05c4_Version_8111.kl": """
key 0x134   BUTTON_X
key 0x130   BUTTON_A
key 0x131   BUTTON_B
key 0x133   BUTTON_Y
key 0x136   BUTTON_L1
key 0x137   BUTTON_R1
key 0x138   BUTTON_L2
key 0x139   BUTTON_R2
key 0x13d   BUTTON_THUMBL
key 0x13e   BUTTON_THUMBR
key 0x13a   BUTTON_SELECT
key 0x13b   BUTTON_START
key 0x13c   BUTTON_MODE
""",
    "Vendor_057e_Product_2009.kl": """
key 0x130    BUTTON_A
key 0x131    BUTTON_B
key 0x133    BUTTON_Y
key 0x134    BUTTON_X
key 0x136    BUTTON_L1
key 0x137    BUTTON_R1
key 0x138    BUTTON_L2
key 0x139    BUTTON_R2
key 0x13d    BUTTON_THUMBL
key 0x13e    BUTTON_THUMBR
key 0x13a    BUTTON_SELECT
key 0x13b    BUTTON_START
key 0x135    BUTTON_MODE
key 0x13c    HOME
""",
    "Vendor_1532_Product_0707.kl": """
key 0x133    BUTTON_X
key 0x130    BUTTON_A
key 0x131    BUTTON_B
key 0x134    BUTTON_Y
key 0x136    BUTTON_L1
key 0x137    BUTTON_R1
key 0x138    BUTTON_L2
key 0x139    BUTTON_R2
key 0x13d    BUTTON_THUMBL
key 0x13e    BUTTON_THUMBR
key 0x13a    BUTTON_SELECT
key 0x13b    BUTTON_START
key 0xac     BUTTON_MODE
key 0x9e     BACK
""",
    "Vendor_2dc8_Product_6101.kl": """
key 304      BUTTON_B
key 305      BUTTON_A
key 307      BUTTON_Y
key 308      BUTTON_X
key 310      BUTTON_L1
key 312      BUTTON_L2
key 311      BUTTON_R1
key 313      BUTTON_R2
key 306      BUTTON_MODE
key 314      BUTTON_SELECT
key 315      BUTTON_START
key 317      BUTTON_THUMBL
key 318      BUTTON_THUMBR
""",
    "Vendor_0f0d_Product_00c1.kl": """
key 0x130 BUTTON_X
key 0x131 BUTTON_A
key 0x132 BUTTON_B
key 0x133 BUTTON_Y
key 0x134 BUTTON_L1
key 0x135 BUTTON_R1
key 0x136 BUTTON_L2
key 0x137 BUTTON_R2
key 0x138 BUTTON_SELECT
key 0x139 BUTTON_START
key 0x13a BUTTON_THUMBL
key 0x13b BUTTON_THUMBR
key 0x13c HOME
key 0x13d BUTTON_MODE
""",
    "Vendor_1532_Product_1009.kl": """
key 0x130    BUTTON_X
key 0x131    BUTTON_A
key 0x132    BUTTON_B
key 0x133    BUTTON_Y
key 0x134    BUTTON_L1
key 0x135    BUTTON_R1
key 0x136    BUTTON_L2
key 0x137    BUTTON_R2
key 0x13a    BUTTON_THUMBL
key 0x13b    BUTTON_THUMBR
key 0x138    BUTTON_SELECT
key 0x139    BUTTON_START
key 0x13c     BUTTON_MODE
key 0x13d   BUTTON_1
""",
    "Vendor_046d_Product_c219.kl": """
key 304   BUTTON_X
key 305   BUTTON_A
key 306   BUTTON_B
key 307   BUTTON_Y
key 308   BUTTON_L1
key 309   BUTTON_R1
key 310   BUTTON_L2
key 311   BUTTON_R2
key 312   BACK
key 313   BUTTON_START
key 314   BUTTON_THUMBL
key 315   BUTTON_THUMBR
""",
}

# SDL_GameControllerDB (gamecontrollerdb.txt, platform:Linux), the fields for these GUIDs.
SDL = {
    "030000005e0400008e02000014010000": {"a": "b0", "b": "b1", "x": "b2", "y": "b3", "leftshoulder": "b4",
                                         "rightshoulder": "b5", "back": "b6", "start": "b7", "guide": "b8"},
    "050000005e040000200b000013050000": {"x": "b3", "y": "b4", "leftshoulder": "b6", "rightshoulder": "b7",
                                         "back": "b10", "start": "b11", "guide": "b12"},
    "050000005e040000fd02000003090000": {"x": "b3", "y": "b4", "leftshoulder": "b6", "rightshoulder": "b7",
                                         "back": "b15", "start": "b11", "guide": "b16"},
    "050000005e040000e002000003090000": {"a": "b0", "b": "b1", "x": "b2", "y": "b3", "leftshoulder": "b4",
                                         "rightshoulder": "b5", "back": "b6", "start": "b7", "guide": "b10"},
    "030000004c050000e60c000011810000": {"a": "b0", "b": "b1", "x": "b3", "y": "b2", "leftshoulder": "b4",
                                         "rightshoulder": "b5"},
    "030000004c050000c405000011810000": {"a": "b0", "b": "b1", "x": "b3", "y": "b2", "leftshoulder": "b4",
                                         "rightshoulder": "b5"},
    "030000007e0500000920000011810000": {"a": "b0", "b": "b1", "x": "b3", "y": "b2", "leftshoulder": "b5",
                                         "rightshoulder": "b6"},
    "03000000d620000011a7000011010000": {"a": "b1", "b": "b2", "x": "b0", "y": "b3", "leftshoulder": "b4",
                                         "rightshoulder": "b5", "back": "b8", "start": "b9", "guide": "b12"},
    "030000000d0f00006600000011010000": {"a": "b1", "b": "b2", "x": "b0", "y": "b3", "leftshoulder": "b4",
                                         "rightshoulder": "b5", "back": "b8", "start": "b9", "guide": "b12"},
    "030000006d04000019c2000011010000": {"a": "b1", "b": "b2", "x": "b0", "y": "b3", "leftshoulder": "b4",
                                         "rightshoulder": "b5", "back": "b8", "start": "b9"},
    "03000000bc2000000055000011010000": {"a": "b0", "b": "b1", "x": "b3", "y": "b4", "leftshoulder": "b6",
                                         "rightshoulder": "b7", "back": "b10", "start": "b11"},
    "05000000e804000000a000001b010000": {"a": "b0", "b": "b1", "x": "b3", "y": "b4", "leftshoulder": "b6",
                                         "rightshoulder": "b7", "back": "b10", "start": "b11"},
}
SDL_FIELD_POSITION = {"a": "South", "b": "East", "x": "West", "y": "North", "leftshoulder": "L1",
                      "rightshoulder": "R1", "back": "Select", "start": "Start", "guide": "Home"}

# The keycode by position (NanoPadStandard.h's kStandardButtons' names).
POSITION_KEYCODE = {"South": "BUTTON_A", "East": "BUTTON_B", "North": "BUTTON_Y", "West": "BUTTON_X",
                    "L1": "BUTTON_L1", "R1": "BUTTON_R1", "L2": "BUTTON_L2", "R2": "BUTTON_R2",
                    "L3": "BUTTON_THUMBL", "R3": "BUTTON_THUMBR", "Start": "BUTTON_START",
                    "Select": "BUTTON_SELECT", "Home": "BUTTON_MODE"}


def kl_lines(name):
    out = {}
    for line in KL[name].strip().splitlines():
        parts = line.split()
        out[int(parts[1], 0)] = parts[2]
    return out


def sdl_order(keys):
    """SDL's Linux joystick numbers its buttons BTN_JOYSTICK (0x120) to KEY_MAX first, then 0 up."""
    keys = sorted(keys)
    return [k for k in keys if k >= 0x120] + [k for k in keys if k < 0x120]


def header_tables():
    text = read(HEADER)
    tables = {}
    std = re.search(r"kStandardButtons\[\] = \{(.*?)\n\};", text, re.S).group(1)
    tables["Standard"] = {m.group(1): (int(m.group(2)), -1)
                          for m in re.finditer(r"\{Phys::(\w+), (\d+), akey::\w+, \"\w+\", (?:true|false)\}", std)}
    for fam, name in (("XInput", "kXInputButtons"), ("XboxBtLegacy", "kXboxBtLegacyButtons"),
                      ("NintendoPrint", "kNintendoPrintButtons"), ("DirectInput", "kDirectInputButtons")):
        body = re.search(name + r"\[\] = \{(.*?)\n\};", text, re.S).group(1)
        tables[fam] = {m.group(1): (int(m.group(2)), int(m.group(3)))
                       for m in re.finditer(r"\{Phys::(\w+), (-?\d+), (-?\d+)\}", body)}
    return tables


# hidGenericCodes' makers, written out once more; None is every other product of the vendor. Every other id is
# DirectInput where the header's table has it, which directinput.txt proves, else XInput.
HID_GENERIC = {
    (0x2DC8, 0x6101): "NintendoPrint", (0x2DC8, 0x301B): "XInput", (0x2DC8, None): "Standard",
    (0x054C, None): "Standard", (0x057E, None): "Standard",
}
# The pads whose own driver leaves their buttons as hid-input.c numbers them (numberedByItsMaker).
MAKERS_NUMBERING = {("logitech", 0x046D, 0xC219), ("betop", 0x20BC, 0x5500), ("samsung", 0x04E8, 0xA000)}


def directinput_ids():
    """The header's kDirectInputPads, in its order: (vendor, product)."""
    body = re.search(r"kDirectInputPads\[\] = \{(.*?)\n\};", read(HEADER), re.S).group(1)
    return [(int(i, 16) >> 16, int(i, 16) & 0xFFFF) for i in re.findall(r"0x[0-9a-f]{8}", body)]


def proof_lines():
    """directinput.txt: {(vendor, product): [the fields of an SDL line ({name: [values]}), or a key layout's name]}."""
    out = {}
    for line in read(DIRECTINPUT).splitlines():
        if line.startswith("#"):
            continue
        m = re.fullmatch(r"([0-9a-f]{4}):([0-9a-f]{4}) (Vendor_\1_Product_\2\.kl)", line)
        if m:
            out.setdefault((int(m.group(1), 16), int(m.group(2), 16)), []).append(m.group(3))
            continue
        guid = bytes.fromhex(line[:32])
        fields = {}
        for name, value in (f.split(":", 1) for f in line.split(",")[2:] if ":" in f):
            fields.setdefault(name, []).append(value)
        out.setdefault((guid[4] | guid[5] << 8, guid[8] | guid[9] << 8), []).append(fields)
    return out


def pad_codes_for(vendor, product, driver, phys):
    """padCodesFor, written out once more."""
    if phys == "gammapad-virtual" or phys.startswith("gammapad-virtual:p"):
        return "XInput"
    m = re.match(r"thimsy-padd/p[0-9]+(?:/([^/]*))?", phys)
    if m:
        return {"x": "XInput", "l": "XboxBtLegacy"}.get(m.group(1), "Standard")
    if driver == "xpad":
        return "XInput"
    if vendor == 0x045E and product == 0x02E0:
        return "XboxBtLegacy"
    if vendor == 0x045E or driver == "microsoft":
        return "XInput"
    if driver == "hid-generic" or (driver, vendor, product) in MAKERS_NUMBERING:
        return (HID_GENERIC.get((vendor, product)) or HID_GENERIC.get((vendor, None)) or
                ("DirectInput" if (vendor, product) in directinput_ids() else "XInput"))
    return "Standard"


class PadCodesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.doc = json.loads(read(ROWS))
        cls.rows = cls.doc["rows"]
        cls.tables = header_tables()

    def test_header_tables_have_every_position(self):
        for fam, table in self.tables.items():
            self.assertEqual(set(table), set(POSITION_KEYCODE), fam)
        std = self.tables["Standard"]
        self.assertEqual(std["North"][0], CODES["BTN_NORTH"])
        self.assertEqual(std["West"][0], CODES["BTN_WEST"])
        self.assertEqual(self.tables["XInput"]["West"][0], CODES["BTN_X"])  # 307: xpad's X
        self.assertEqual(self.tables["XInput"]["North"][0], CODES["BTN_Y"])

    def test_rows_follow_their_drivers(self):
        checked = 0
        for row in self.rows:
            faces = DRIVER_FACES.get(row["driver"]) or DRIVER_FACES.get((row["driver"], row["family"]))
            if not faces or row["family"] == "XboxBtLegacy":  # that firmware numbers X 3 and Y 4
                continue
            kernel, prints = faces
            for letter, code_name in kernel.items():
                pos = prints[letter]
                self.assertEqual(row["codes"][pos], CODES[code_name], (row["id"], letter))
            checked += 1
        self.assertGreaterEqual(checked, 9)

    def test_rows_keycodes_are_the_layouts(self):
        checked = 0
        for row in self.rows:
            kl = row.get("kl")
            if not kl:
                continue
            lines = kl_lines(kl["file"])
            self.assertEqual({int(k): v for k, v in kl["keycodes"].items()},
                             {c: lines[c] for c in map(int, kl["keycodes"])}, row["id"])
            skip = kl.get("skip", {})
            for pos, code in row["codes"].items():
                if pos in skip:
                    continue
                self.assertEqual(lines.get(code), POSITION_KEYCODE[pos], (row["id"], pos, code, kl["file"]))
            checked += 1
        self.assertGreaterEqual(checked, 11)

    def test_rows_sdl_fields_resolve_to_their_codes(self):
        checked = 0
        for row in self.rows:
            sdl = row.get("sdl")
            if not sdl:
                continue
            guid = sdl["guid"]
            self.assertIn(guid, SDL, row["id"])
            fields = {k: v for k, v in sdl.items() if k != "guid"}
            self.assertEqual(fields, SDL[guid], row["id"])
            order = sdl_order(row["keys"])
            for field, button in fields.items():
                pos = SDL_FIELD_POSITION[field]
                index = int(button[1:])
                self.assertEqual(order[index], row["codes"][pos], (row["id"], field))
            checked += 1
        self.assertGreaterEqual(checked, 6)

    def test_rows_and_header_agree(self):
        for row in self.rows:
            fam = row["family"]
            got = pad_codes_for(int(row["vendor"], 16), int(row["product"], 16), row["driver"], row["phys"])
            self.assertEqual(got, fam, row["id"])
            table = self.tables[fam]
            for pos, code in row["codes"].items():
                self.assertIn(code, table[pos], (row["id"], pos))
                self.assertTrue(set(row["codes"].values()) <= set(row["keys"]), row["id"])

    def test_a_pad_with_no_driver_of_its_own(self):
        # Its left button is 307, as on an Xbox pad and in Generic.kl: an Amazon Luna, an 8BitDo Ultimate 2C.
        self.assertEqual(pad_codes_for(0x0171, 0x0419, "hid-generic", "a0:b1:c2:d3:e4:f7"), "XInput")
        self.assertEqual(pad_codes_for(0x2DC8, 0x301B, "hid-generic", ""), "XInput")
        # An 8BitDo pad nobody has read stays as it was: its top and left buttons may be by a Nintendo print.
        self.assertEqual(pad_codes_for(0x2DC8, 0x6006, "hid-generic", ""), "Standard")
        # Sony's and Nintendo's pads without their drivers, and an unknown driver, stay as they were.
        self.assertEqual(pad_codes_for(0x054C, 0x0CE6, "hid-generic", ""), "Standard")
        self.assertEqual(pad_codes_for(0x057E, 0x2009, "hid-generic", ""), "Standard")
        self.assertEqual(pad_codes_for(0x2DC8, 0x6006, "", ""), "Standard")
        # The header names the same ids (the rule above is this file's own copy).
        header = read(HEADER)
        self.assertIn('if (driver == "hid-generic" || numberedByItsMaker(driver, vendor, product)) '
                      'return hidGenericCodes(vendor, product);', header)
        self.assertEqual({(d, int(v, 16), int(p, 16)) for d, v, p in re.findall(
            r'driver == "(\w+)" && vendor == (0x[0-9a-f]{4}) && product == (0x[0-9a-f]{4})', header)}, MAKERS_NUMBERING)
        body = re.search(r"inline PadCodes hidGenericCodes\(int vendor, int product\) \{(.*?)\n\}", header, re.S).group(1)
        self.assertEqual({int(v, 16) for v in re.findall(r"case (0x[0-9a-f]{4}):", body)}, {v for v, _ in HID_GENERIC})
        self.assertEqual({int(p, 16) for p in re.findall(r"product == (0x[0-9a-f]{4})", body)},
                         {p for _, p in HID_GENERIC if p is not None})
        self.assertIn("default: return isDirectInputPad(vendor, product) ? PadCodes::DirectInput : PadCodes::XInput;",
                      body)

    def test_every_directinput_id_has_its_own_line(self):
        ids = directinput_ids()
        self.assertEqual(ids, sorted(set(ids)))
        proofs = proof_lines()
        self.assertEqual(ids, sorted(proofs))
        # A maker's own rule comes before the table, so none of its pads is in it.
        self.assertFalse({v for v, _ in ids} & {v for v, _ in HID_GENERIC})
        want = {"x": "b0", "a": "b1", "b": "b2", "y": "b3", "leftshoulder": "b4", "rightshoulder": "b5",
                "lefttrigger": "b6", "righttrigger": "b7", "back": "b8", "start": "b9", "leftstick": "b10",
                "rightstick": "b11"}
        for ident, lines in proofs.items():
            for fields in lines:
                if isinstance(fields, str):
                    continue
                for name in "abxy":
                    self.assertEqual(fields.get(name), [want[name]], ident)
                for name, button in want.items():
                    # A trigger or a stick click given as an axis says nothing of the buttons.
                    buttons = [v for v in fields.get(name, []) if re.fullmatch(r"b\d+", v)]
                    if buttons:
                        self.assertIn(button, buttons, (ident, name))
                # The axes mergedRoutes gives the family: a pad with a DualShock 4's triggers has a stick on a2 and
                # a5 (ABS_Z and ABS_RZ of six) or none, and none with six has it on a3 and a4 (ABS_RX and ABS_RY).
                stick = (fields.get("rightx"), fields.get("righty"))
                if fields.get("lefttrigger") == ["a3"]:
                    self.assertIn(stick, ((["a2"], ["a5"]), (None, None)), ident)
                if any(v.endswith("a5") for values in fields.values() for v in values):
                    self.assertNotEqual(stick, (["a3"], ["a4"]), ident)
        # Pads that a line with a trigger or a stick click on an axis proves, and Bigben's PS3 pad, whose driver our
        # image does not build.
        self.assertLessEqual({(0x0738, 0x8838), (0x06A3, 0xF622), (0x06A3, 0xF518), (0x146B, 0x0902)}, set(ids))
        # The table names pads by hid-generic's word: with that driver built, its own name decides.
        self.assertEqual(pad_codes_for(0x146B, 0x0902, "hid-generic", ""), "DirectInput")
        self.assertEqual(pad_codes_for(0x146B, 0x0902, "bigben", ""), "Standard")

    def test_pads_whose_driver_only_adds_rumble(self):
        self.assertEqual(pad_codes_for(0x046D, 0xC219, "logitech", ""), "DirectInput")
        self.assertEqual(pad_codes_for(0x20BC, 0x5500, "betop", ""), "XInput")
        self.assertEqual(pad_codes_for(0x04E8, 0xA000, "samsung", ""), "XInput")
        # The same drivers' other pads have not been read: as they were.
        self.assertEqual(pad_codes_for(0x046D, 0xC216, "logitech", ""), "Standard")

    def test_hid_generic_pads_of_another_order(self):
        by_id = {r["id"]: r["codes"] for r in self.rows}
        # 8BitDo's SN30 Pro: X, the top button of its Nintendo print, is 307; the bottom one, B, 305.
        sn30 = by_id["8bitdo-sn30-pro-dinput"]
        self.assertEqual([sn30[p] for p in ("South", "East", "West", "North", "Home")], [305, 304, 308, 307, 306])
        # The HORIPAD S and the Raiju Ultimate: left, bottom, right, top, then L1.
        for pad in ("horipad-s", "razer-raiju-ultimate-bt", "powera-switch-wired", "horipad-4-ps4", "logitech-f710-d"):
            self.assertEqual([by_id[pad][p] for p in ("West", "South", "East", "North", "L1")],
                             [304, 305, 306, 307, 308], pad)

    def test_the_family_a_phys_names(self):
        # gammapad's player devices, and padd's: the phys wins over the ids.
        for phys, want in (("gammapad-virtual:p2", "XInput"), ("thimsy-padd/p2", "Standard"),
                           ("thimsy-padd/p12/x/usb-1/input0", "XInput"), ("thimsy-padd/p4/l", "XboxBtLegacy"),
                           ("thimsy-padd/p3/xhci/input0", "Standard")):
            self.assertEqual(pad_codes_for(0x054C, 0x0CE6, "playstation", phys), want, phys)

    def test_the_crossed_pair(self):
        # The cross OA-76 Q10 fixes: the same code is a different position on xpad and gamepad.rst pads.
        by_id = {r["id"]: r for r in self.rows}
        self.assertEqual(by_id["xpad-xbox360"]["codes"]["West"], by_id["hid-playstation-dualsense"]["codes"]["North"])
        self.assertEqual(by_id["xpad-xbox360"]["codes"]["North"], by_id["hid-playstation-dualsense"]["codes"]["West"])

    def test_padd_and_nano_read_by_family(self):
        # Each reader goes through the shared family tables (by name, so a harmless refactor of the
        # call around them does not fail this): padd's hotkey layer, merger and router;
        # Nano's Linux input policy and NanoAbxy.
        uses = {
            os.path.join(PADD, "src", "core", "Chords.cpp"): [r"\btoStandard\("],
            os.path.join(PADD, "src", "core", "Merger.cpp"): [r"\bphysOf\(codes"],
            os.path.join(PADD, "src", "core", "Router.cpp"): [r"\battachMember\([^;]*\bpadCodesOf\("],
            os.path.join(NANO, "platform", "linux", "InputPolicy.cpp"): [r"\bpadCodesFromNumber\("],
            ABXY: [r'#include "NanoPadStandard\.h"', r"\btoStandard\(", r"\bunswapWith\("],
        }
        for path, patterns in uses.items():
            text = read(path)
            for pattern in patterns:
                self.assertRegex(text, pattern, os.path.relpath(path, ROOT))
        # The tap's pad record carries a family as its number: the enum's values are 0 to n - 1, in the
        # order the record documents, and kPadCodesCount is n.
        header = read(HEADER)
        enum = re.search(r"enum class PadCodes : uint8_t \{([^}]*)\};", header)
        self.assertIsNotNone(enum)
        values = [tuple(x.strip() for x in m.split("=")) for m in enum.group(1).split(",") if m.strip()]
        self.assertEqual([name for name, _ in values], ["Standard", "XInput", "XboxBtLegacy", "NintendoPrint", "DirectInput"])
        self.assertEqual([int(v) for _, v in values], list(range(len(values))))
        count = re.search(r"kPadCodesCount = (\d+);", header)
        self.assertIsNotNone(count)
        self.assertEqual(int(count.group(1)), len(values))


if __name__ == "__main__":
    unittest.main()
