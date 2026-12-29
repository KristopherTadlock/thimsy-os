"""Player LEDs and lightbars (docs/linux/controls.md 4.12; the owner's OA-76 Q7), checked before any
build runs the C++.

nano/NanoPadLights.h holds the rule thimsy-padd (Linux) and gammapad (Android, after the AOSP job)
light pads by: each driver's own player pattern, the PS4 lightbar colours, which leds/ directory is a
pad's. Its shared cases, nano/test/fixtures/padlights/cases.json, are run by Nano's
NanoPadLights_test. This file checks what that test cannot while builds are paused (OA-36):

- the header's tables are the kernel drivers' own, written here in the drivers' form (hid-playstation's
  BIT() masks, hid-nintendo's and hid-sony's rows, xpad's ring commands);
- every case in the fixture follows the rule written out here once more (classify the names, the
  writes for each player, the search upwards), so a wrong case is caught now;
- thimsy-padd and its packaging use the header, and its Router lights pads when their player changes.

Fork-only: it never gates an Android build. Run with

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_padlights.py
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
HEADER = os.path.join(NANO, "NanoPadLights.h")
CASES = os.path.join(NANO, "test", "fixtures", "padlights", "cases.json")


def read(path):
    with open(path, "r", encoding="utf-8") as fh:
        return fh.read()


def bit(n):
    return 1 << n


# The drivers' own tables (torvalds/linux master, read 2026-11-30), in their own form.
# hid-playstation.c, dualsense_set_player_leds: "player_ids[5]", bit i is LED player-(i+1).
KERNEL_PS5 = [bit(2), bit(3) | bit(1), bit(4) | bit(2) | bit(0), bit(4) | bit(3) | bit(1) | bit(0),
              bit(4) | bit(3) | bit(2) | bit(1) | bit(0)]
# hid-nintendo.c, joycon_player_led_patterns[JC_NUM_LED_PATTERNS][JC_NUM_LEDS].
KERNEL_NINTENDO = [[1, 0, 0, 0], [1, 1, 0, 0], [1, 1, 1, 0], [1, 1, 1, 1],
                   [1, 0, 0, 1], [1, 0, 1, 0], [1, 0, 1, 1], [0, 1, 1, 0]]
# hid-sony.c, sixaxis_set_leds_from_id: sixaxis_leds[10][4] (0x01 on, 0x00 off).
KERNEL_PS3 = [[0x01, 0x00, 0x00, 0x00], [0x00, 0x01, 0x00, 0x00], [0x00, 0x00, 0x01, 0x00],
              [0x00, 0x00, 0x00, 0x01], [0x01, 0x00, 0x00, 0x01], [0x00, 0x01, 0x00, 0x01],
              [0x00, 0x00, 0x01, 0x01], [0x01, 0x00, 0x01, 0x01], [0x00, 0x01, 0x01, 0x01],
              [0x01, 0x01, 0x01, 0x01]]
# hid-playstation.c, dualshock4_set_default_lightbar_colors: player_colors[4][3], RGB.
KERNEL_LIGHTBAR = [[0x00, 0x00, 0x40], [0x40, 0x00, 0x00], [0x00, 0x40, 0x00], [0x20, 0x00, 0x20]]
# xpad.c, xpad_send_led_command's comment: "6: 1/top-left on" to "9: 4/bottom-right on".
KERNEL_XPAD_PLAYER_1 = 6
# hid-playstation.c, ps_lightbar_register: led_cdev->max_brightness = 255.
KERNEL_RGB_MAX = 255


def table(text, name):
    """A constexpr table of numbers in the header, as rows of ints."""
    m = re.search(r"inline constexpr unsigned char %s\[\d+\]\[\d+\] = \{(.*?)\};" % name, text, re.S)
    if not m:
        raise AssertionError("no table " + name)
    rows = re.findall(r"\{([^{}]*)\}", m.group(1))
    return [[int(x, 0) for x in r.split(",") if x.strip()] for r in rows]


def constant(text, name):
    m = re.search(r"inline constexpr int %s = (\d+);" % name, text)
    if not m:
        raise AssertionError("no constant " + name)
    return int(m.group(1))


# ---- the rule, once more ----

def split_name(name):
    if ":" not in name:
        return "", ""
    head, function = name.rsplit(":", 1)
    colour = head.rsplit(":", 1)[-1]
    return colour, function


def number_after(prefix, s):
    if not s.startswith(prefix) or len(s) == len(prefix) or not s[len(prefix):].isdigit():
        return -1
    return int(s[len(prefix):])


def classify(names):
    rings = [n for n in names if number_after("xpad", n) >= 0]
    player, sony, rgb3, multi = {}, {}, {}, None
    bar_colour = None
    for n in names:
        if n in rings:
            continue
        colour, function = split_name(n)
        if function == "player-1":
            bar_colour = colour
        k = number_after("player-", function)
        if 1 <= k <= 5:
            player[k] = n
        j = number_after("sony", function)
        if 1 <= j <= 4 and colour == "":
            sony[j] = n
        if function in ("red", "green", "blue", "global"):
            rgb3[function] = n
        elif function == "indicator" and colour == "rgb":
            multi = n

    def same(k):
        return k in player and split_name(player[k])[0] == bar_colour

    bar, bar_leds = "none", []
    if bar_colour is not None and all(same(k) for k in (1, 2, 3, 4)):
        bar = "ps5" if same(5) else "nintendo"
        bar_leds = [player[k] for k in range(1, 6 if bar == "ps5" else 5)]
    elif all(k in sony for k in (1, 2, 3, 4)):
        bar, bar_leds = "ps3", [sony[k] for k in (1, 2, 3, 4)]
    if not all(c in rgb3 for c in ("red", "green", "blue")):
        rgb3 = {}
    return {"ring": rings[0] if len(rings) == 1 else None, "bar": bar, "bar_leds": bar_leds, "rgb3": rgb3,
            "multi": multi}


def writes(s, player):
    if player < 1:
        return []
    i = player - 1
    out = []
    if s["ring"]:
        out.append("%s/brightness=%d" % (s["ring"], KERNEL_XPAD_PLAYER_1 + i % 4))
    for k, led in enumerate(s["bar_leds"]):
        if s["bar"] == "ps5":
            on = (KERNEL_PS5[i % 5] >> k) & 1
        elif s["bar"] == "nintendo":
            on = KERNEL_NINTENDO[i % 8][k]
        else:
            on = KERNEL_PS3[i % 10][k]
        out.append("%s/brightness=%d" % (led, on))
    c = KERNEL_LIGHTBAR[i % 4]
    if s["rgb3"]:
        for k, colour in enumerate(("red", "green", "blue")):
            out.append("%s/brightness=%d" % (s["rgb3"][colour], c[k]))
        if "global" in s["rgb3"]:
            out.append("%s/brightness=1" % s["rgb3"]["global"])
    if s["multi"]:
        out.append("%s/multi_intensity=%d %d %d" % (s["multi"], c[0], c[1], c[2]))
        out.append("%s/brightness=%d" % (s["multi"], KERNEL_RGB_MAX))
    return out


HID = re.compile(r"^[0-9A-Fa-f]{4}:[0-9A-Fa-f]{4}:[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}$")
USB = re.compile(r"^[0-9][0-9.]*-[0-9][0-9.\-]*$")


def search(path):
    p = path.rstrip("/")
    if "/" not in p or p.rfind("/") == 0:
        return []
    p = p[:p.rfind("/")]
    out = []
    while len(out) < 6 and len(p) > 1 and p not in ("/sys/devices", "/sys"):
        out.append(p)
        base = p[p.rfind("/") + 1:]
        if HID.match(base) or USB.match(base):
            break
        if p.rfind("/") <= 0:
            break
        p = p[:p.rfind("/")]
    return out


@unittest.skipUnless(os.path.isfile(HEADER) and os.path.isfile(CASES), "no NanoPadLights.h here")
class PadLights(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.header = read(HEADER)
        cls.cases = json.loads(read(CASES))

    def test_the_headers_tables_are_the_drivers(self):
        ps5 = table(self.header, "kPs5Bar")
        self.assertEqual(ps5, [[(v >> k) & 1 for k in range(5)] for v in KERNEL_PS5])
        self.assertEqual(table(self.header, "kNintendoBar"), KERNEL_NINTENDO)
        self.assertEqual(table(self.header, "kPs3Bar"), KERNEL_PS3)
        self.assertEqual(table(self.header, "kLightbar"), KERNEL_LIGHTBAR)
        self.assertEqual(constant(self.header, "kXpadRingFirst"), KERNEL_XPAD_PLAYER_1)
        self.assertEqual(constant(self.header, "kRgbBrightness"), KERNEL_RGB_MAX)

    def test_every_driver_case_follows_the_rule(self):
        checked = 0
        drivers = set()
        for c in self.cases["drivers"]:
            s = classify(c["leds"])
            self.assertEqual(s["bar"], c["bar"], c["name"])
            for player, want in c["writes"]:
                self.assertEqual(writes(s, player), want, "%s, player %d" % (c["name"], player))
                checked += 1
            self.assertTrue(c["source"], c["name"])
            drivers.update(d.strip() for d in c["driver"].split(","))
        self.assertGreaterEqual(checked, 40)
        # The drivers the owner named, and the PS3 pad's.
        for d in ("xpad", "hid-playstation", "hid-nintendo", "hid-sony"):
            self.assertIn(d, drivers)

    def test_every_search_case_follows_the_rule(self):
        for c in self.cases["search"]:
            self.assertEqual(search(c["path"]), c["dirs"], c["note"])

    def test_the_rule_has_what_the_owner_asked(self):
        # Players 1 to 4 differ on every kind of light; beyond the table each wraps as its driver does.
        for leds in (["xpad0"], ["d:white:player-%d" % k for k in range(1, 6)],
                     ["d:green:player-%d" % k for k in range(1, 5)], ["d::sony%d" % k for k in range(1, 5)],
                     ["d:red", "d:green", "d:blue", "d:global"]):
            seen = [tuple(writes(classify(leds), p)) for p in (1, 2, 3, 4)]
            self.assertEqual(len(set(seen)), 4, leds)
        # The home LED of a Pro Controller is never a player LED.
        pro = ["p:blue:player-5"] + ["p:green:player-%d" % k for k in range(1, 5)]
        self.assertFalse(any("blue" in w for w in writes(classify(pro), 5)))

    def test_padd_lights_pads_with_the_header(self):
        router = read(os.path.join(PADD, "src", "core", "Router.cpp"))
        body = re.search(r"void Router::reconcile\(.*?\n\}", router, re.S).group(0)
        self.assertIn("showPlayers();", body)
        self.assertIn("host_->lights(id, player);", router)
        main = read(os.path.join(PADD, "src", "main.cpp"))
        self.assertIn('#include "NanoPadLights.h"', main)
        self.assertIn("android::padlights::showPlayer(m.sysPath, m.lit", main)
        # The pads of one Xbox 360 wireless receiver: padd keeps each pad's ring from the moment it comes
        # (before the Router lights it) and counts only the rings of pads that are still there.
        opened = re.search(r"void Daemon::openPad\(.*?\n\}", main, re.S).group(0)
        self.assertIn("p.ring = android::padlights::findLeds(p.sysPath", opened)
        self.assertLess(opened.index("p.ring = "), opened.index("router_.padArrived("))
        self.assertIn("&m.ring, ringsTaken(m))", main)
        taken = re.search(r"Daemon::ringsTaken\(.*?\n\}", main, re.S).group(0)
        self.assertIn("p->src->connected()", taken)
        self.assertIn("n.sysPath = real;", read(os.path.join(PADD, "src", "io", "EvdevSource.cpp")))
        for rel in ("CMakeLists.txt", "Makefile"):
            self.assertIn("NanoPadLights.h", read(os.path.join(PADD, rel)), rel)
        mk = read(os.path.join(ROOT, "linux", "package", "thimsy-padd", "thimsy-padd.mk"))
        self.assertRegex(mk, r"THIMSY_PADD_NANO_HEADERS = [^\n]*\\\n[^\n]*NanoPadLights\.h")
        self.assertIn("test/unit/NanoPadLights_test.cpp", read(os.path.join(NANO, "build", "sources.txt")))


class Helpers(unittest.TestCase):
    def test_split_and_search(self):
        self.assertEqual(split_name("input8:white:player-1"), ("white", "player-1"))
        self.assertEqual(split_name("input8:red"), ("input8", "red"))
        self.assertEqual(split_name("0003:054C:0268.0005::sony1"), ("", "sony1"))
        self.assertEqual(split_name("xpad0"), ("", ""))
        self.assertTrue(USB.match("3-1.4.2"))
        self.assertFalse(USB.match("1-1:1.0"))
        self.assertFalse(USB.match("serial1-0"))
        self.assertTrue(HID.match("0005:057E:2009.0003"))


if __name__ == "__main__":
    unittest.main()
