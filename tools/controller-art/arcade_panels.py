#!/usr/bin/env python3
"""The arcade panel drawings of Nano's button map (arcade_controls_plan.md §7.4, phase 4).

usage: arcade_panels.py NANO_DIR        writes NANO_DIR/ps3xmb/controllers/svg/<id>.svg and the
                                        drawings' entries in NANO_DIR/ps3xmb/controllers/controllers.json
       arcade_panels.py --check NANO_DIR  exits 1 when either differs from what this script writes

Ten drawings in the style of the project's arcade6 and neogeo panels (the same frame, colours and
label rules), for the panel classes the arcade tables name: arcade1..arcade4 (a stick and one to four
buttons), twinstick, dial, trackball, lightgun, driving and flight. Each follows the anchor contract
of button_map_overlay_plan.md §6.3: every control Nano labels is a shape whose id is its anchor id,
drawn only in the two tones (#EDEDED ink, #2E2E2E body), so the panel can light it; controllers.json
gives each anchor's centre, radius, side and label point in viewBox units.

Label points follow the existing panels (and arcade_panels_test checks that this script reproduces
arcade6's and neogeo's entries from their geometry): a west or east label sits beside the body at
the anchor's height; north and south labels are spread 180 units apart, centred on their anchors'
mean, just above or below the body; labelBounds leave a 170-unit label box on every side used.

The drawings are original works of the Thimsy OS project (CC BY-NC 4.0, ps3xmb/controllers/LICENSE,
ATTRIBUTION.md); this script is MIT, as the LICENSE says of the generator scripts.
"""

import json
import math
import os
import sys

INK, BODY = "#EDEDED", "#2E2E2E"
SCALE = 0.95057          # the panels' transform: scale(0.95057) translate(26 26)
SHIFT = 26
VIEW_W, VIEW_H = 1000, 525
FRAME_W, FRAME_H, STROKE = 1000, 500, 28
GAP, BOX_W, BOX_H, SPREAD = 44, 170, 44, 180
DIR_OFFSET, DIR_R = 79.2, 40.8   # a stick's direction anchors, local units


def vb(v):
    """A local coordinate in viewBox units."""
    return round((v + SHIFT) * SCALE, 1)


def vr(r):
    return round(r * SCALE, 1)


BODY_BOX = [vb(-STROKE / 2), vb(-STROKE / 2), vb(FRAME_W + STROKE / 2), vb(FRAME_H + STROKE / 2)]


def r1(x):
    return round(x + 0.0, 1)


class Panel:
    """One drawing: its SVG elements (local units) and anchors."""

    def __init__(self, ident, title):
        self.id, self.title = ident, title
        self.elems = []
        self.anchors = []    # (id, name, kind, x, y, r, side), local units

    def el(self, text):
        self.elems.append(text)

    def anchor(self, ident, name, kind, x, y, r, side):
        self.anchors.append((ident, name, kind, x, y, r, side))

    # ---- controls ----

    def stick(self, ident, name, x, y, side, dirs=True):
        self.el('<circle cx="%g" cy="%g" r="120" fill="none" stroke="%s" stroke-width="8" stroke-linecap="round" '
                'stroke-linejoin="round"/>' % (x, y, INK))
        self.el('<circle cx="%g" cy="%g" r="30" fill="none" stroke="%s" stroke-width="10" stroke-linecap="round" '
                'stroke-linejoin="round"/>' % (x, y, INK))
        self.el('<circle id="%s" cx="%g" cy="%g" r="72" fill="%s"/>' % (ident, x, y, INK))
        self.anchor(ident, name, "stick", x, y, 72, side)
        if dirs:
            for d, dx, dy in (("up", 0, -1), ("down", 0, 1), ("left", -1, 0), ("right", 1, 0)):
                self.anchor("dpad-" + d, "%s %s" % (name, d.capitalize()), "dpad-dir",
                            x + dx * DIR_OFFSET, y + dy * DIR_OFFSET, DIR_R, side)

    def button(self, ident, name, x, y, side, r=48):
        self.el('<circle id="%s" cx="%g" cy="%g" r="%g" fill="%s"/>' % (ident, x, y, r, INK))
        self.anchor(ident, name, "button", x, y, r, side)

    def coin_start(self, coin=(800, 70), start=(910, 75), coin_side="n", start_side="e"):
        cx, cy = coin
        self.el('<rect id="btn-coin" x="%g" y="%g" width="70" height="34" rx="10" ry="10" fill="%s"/>'
                % (cx - 35, cy - 17, INK))
        self.anchor("btn-coin", "Coin", "button", cx, cy, 35, coin_side)
        sx, sy = start
        self.el('<circle id="btn-start" cx="%g" cy="%g" r="26" fill="%s"/>' % (sx, sy, INK))
        self.anchor("btn-start", "Start", "button", sx, sy, 26, start_side)

    # ---- output ----

    def svg(self):
        head = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" width="%d" height="%d">\n'
                '<g transform="scale(%g) translate(%d %d)">\n' % (VIEW_W, VIEW_H, VIEW_W, VIEW_H, SCALE, SHIFT, SHIFT))
        frame = ('<rect x="0" y="0" width="%d" height="%d" rx="36" ry="36" fill="%s" stroke="%s" stroke-width="%d" '
                 'stroke-linejoin="round"/>\n<rect id="body" x="0" y="0" width="%d" height="%d" rx="36" ry="36" '
                 'fill="%s"/>\n' % (FRAME_W, FRAME_H, INK, INK, STROKE, FRAME_W, FRAME_H, BODY))
        return head + frame + "".join(e + "\n" for e in self.elems) + "</g></svg>\n"

    def entry(self, file=None):
        return catalog_entry(self.anchors, self.title, file or "svg/%s.svg" % self.id)


def catalog_entry(anchors, title, file):
    """controllers.json's entry for a panel's anchors (local units), by the panels' label rules."""
    out = []
    for ident, name, kind, x, y, r, side in anchors:
        out.append({"id": ident, "name": name, "kind": kind, "x": vb(x), "y": vb(y), "r": vr(r), "side": side})
    top, bottom = r1(BODY_BOX[1] - GAP), r1(BODY_BOX[3] + GAP)
    left, right = r1(BODY_BOX[0] - GAP), r1(BODY_BOX[2] + GAP)
    for side in ("n", "s"):
        group = [a for a in out if a["side"] == side]
        if not group:
            continue
        mean = sum(a["x"] for a in group) / len(group)
        for i, a in enumerate(sorted(group, key=lambda a: a["x"])):
            a["label"] = [r1(mean + (i - (len(group) - 1) / 2.0) * SPREAD), top if side == "n" else bottom]
    for a in out:
        if a["side"] in ("w", "e"):
            a["label"] = [left if a["side"] == "w" else right, a["y"]]
    sides = {a["side"] for a in out}
    bounds = [r1(left - BOX_W), top - BOX_H if "n" in sides else 0, r1(right + BOX_W),
              r1(bottom + BOX_H) if "s" in sides else VIEW_H]
    bounds = [r1(b) if isinstance(b, float) else b for b in bounds]
    return {
        "file": file,
        "title": title,
        "viewBox": [0, 0, VIEW_W, VIEW_H],
        "aspect": round(VIEW_W / VIEW_H, 4),
        "body": list(BODY_BOX),
        "labelMode": "fixed",
        "labelBounds": bounds,
        "aspectWithLabels": round((bounds[2] - bounds[0]) / (bounds[3] - bounds[1]), 4),
        "anchors": out,
    }


# ---- the drawings ----

def arcade(n):
    names = {1: "one button", 2: "two buttons", 3: "three buttons", 4: "four buttons"}
    p = Panel("arcade%d" % n, "Arcade panel: stick and %s" % names[n])
    p.stick("stick-l", "Stick", 220, 270, "w")
    if n == 1:
        p.button("btn-1", "1", 600, 290, "s")
    elif n == 2:
        p.button("btn-1", "1", 560, 300, "s")
        p.button("btn-2", "2", 690, 270, "s")
    elif n == 3:
        p.button("btn-1", "1", 520, 300, "s")
        p.button("btn-2", "2", 650, 270, "s")
        p.button("btn-3", "3", 780, 270, "s")
    else:   # two rows: 1 2 over 3 4 (Tekken's punches over its kicks)
        p.button("btn-1", "1", 560, 230, "n")
        p.button("btn-2", "2", 690, 200, "n")
        p.button("btn-3", "3", 560, 360, "s")
        p.button("btn-4", "4", 690, 330, "s")
    p.coin_start()
    return p


def twinstick():
    p = Panel("twinstick", "Arcade panel: twin sticks")
    p.stick("stick-l", "Stick", 200, 290, "w")
    p.stick("stick-r", "Right stick", 800, 290, "e", dirs=False)
    p.button("btn-1", "1", 440, 390, "s", r=40)
    p.button("btn-2", "2", 560, 390, "s", r=40)
    p.coin_start(coin=(440, 80), start=(560, 80), start_side="n")
    return p


def dial():
    p = Panel("dial", "Arcade panel: spinner and two buttons")
    x, y = 240, 280
    p.el('<circle cx="%g" cy="%g" r="125" fill="none" stroke="%s" stroke-width="8"/>' % (x, y, INK))
    for i in range(12):   # the knob's grip
        a = math.radians(i * 30)
        p.el('<line x1="%g" y1="%g" x2="%g" y2="%g" stroke="%s" stroke-width="8" stroke-linecap="round"/>'
             % (x + 100 * math.cos(a), y + 100 * math.sin(a), x + 112 * math.cos(a), y + 112 * math.sin(a), INK))
    p.el('<circle id="dial" cx="%g" cy="%g" r="85" fill="%s"/>' % (x, y, INK))
    p.el('<circle cx="%g" cy="%g" r="13" fill="%s"/>' % (x, y - 58, BODY))
    p.anchor("dial", "Spinner", "dial", x, y, 85, "w")
    p.button("btn-1", "1", 570, 300, "s")
    p.button("btn-2", "2", 700, 270, "s")
    p.coin_start()
    return p


def trackball():
    p = Panel("trackball", "Arcade panel: trackball and three buttons")
    x, y = 250, 280
    p.el('<circle cx="%g" cy="%g" r="135" fill="none" stroke="%s" stroke-width="8"/>' % (x, y, INK))
    p.el('<circle id="trackball" cx="%g" cy="%g" r="108" fill="%s"/>' % (x, y, INK))
    p.el('<circle cx="%g" cy="%g" r="22" fill="%s"/>' % (x - 45, y - 45, BODY))
    p.anchor("trackball", "Trackball", "trackball", x, y, 108, "w")
    p.button("btn-1", "1", 560, 310, "s")
    p.button("btn-2", "2", 690, 280, "s")
    p.button("btn-3", "3", 820, 280, "s")
    p.coin_start()
    return p


def lightgun():
    p = Panel("lightgun", "Arcade light gun and two buttons")
    # A pistol facing right: barrel and frame, the grip slanting back, the trigger in its guard.
    p.el('<rect x="555" y="132" width="22" height="22" fill="%s"/>' % INK)
    p.el('<path id="gun" d="M110,150 H580 Q600,150 600,170 V230 Q600,250 580,250 H290 L250,415 Q246,432 228,432 '
         'H130 Q110,432 114,412 L150,250 Q110,250 110,230 Z" fill="%s"/>' % INK)
    p.anchor("gun", "Light gun", "gun", 355, 200, 100, "w")
    p.el('<circle cx="330" cy="296" r="46" fill="none" stroke="%s" stroke-width="8"/>' % INK)
    p.el('<circle id="btn-1" cx="322" cy="288" r="26" fill="%s"/>' % INK)
    p.anchor("btn-1", "Trigger", "button", 322, 288, 26, "s")
    p.button("btn-2", "2", 720, 330, "s")
    p.coin_start()
    return p


def driving():
    p = Panel("driving", "Arcade driving panel: wheel, pedals and gear lever")
    x, y = 260, 270
    # The rim as one filled ring (so the panel can light it), three spokes and the hub.
    p.el('<path id="wheel" fill-rule="evenodd" d="M%g,%g a155,155 0 1,0 310,0 a155,155 0 1,0 -310,0 Z '
         'M%g,%g a122,122 0 1,0 244,0 a122,122 0 1,0 -244,0 Z" fill="%s"/>' % (x - 155, y, x - 122, y, INK))
    p.el('<rect x="%g" y="%g" width="244" height="22" fill="%s"/>' % (x - 122, y - 11, INK))
    p.el('<rect x="%g" y="%g" width="22" height="122" fill="%s"/>' % (x - 11, y, INK))
    p.el('<circle cx="%g" cy="%g" r="40" fill="%s"/>' % (x, y, INK))
    p.anchor("wheel", "Steering wheel", "wheel", x, y, 155, "w")
    # The gear lever: its gate, shaft and knob.
    p.el('<rect x="535" y="150" width="30" height="190" rx="15" ry="15" fill="none" stroke="%s" stroke-width="8"/>' % INK)
    p.el('<rect x="543" y="170" width="14" height="120" fill="%s"/>' % INK)
    p.el('<circle id="btn-gear" cx="550" cy="160" r="40" fill="%s"/>' % INK)
    p.anchor("btn-gear", "Gear Shift", "lever", 550, 160, 40, "n")
    # The pedals: brake (wide) and gas (tall).
    p.el('<rect id="pedal-brake" x="665" y="290" width="100" height="110" rx="14" ry="14" fill="%s"/>' % INK)
    p.anchor("pedal-brake", "Brake Pedal", "pedal", 715, 345, 55, "s")
    p.el('<rect id="pedal-gas" x="810" y="250" width="72" height="150" rx="14" ry="14" fill="%s"/>' % INK)
    p.anchor("pedal-gas", "Gas Pedal", "pedal", 846, 325, 60, "s")
    p.coin_start()
    return p


def flight():
    p = Panel("flight", "Arcade flight panel: stick, throttle and four buttons")
    p.stick("stick-l", "Stick", 200, 270, "w")
    p.el('<rect x="420" y="170" width="40" height="230" rx="20" ry="20" fill="none" stroke="%s" stroke-width="8"/>' % INK)
    p.el('<rect id="throttle" x="395" y="235" width="90" height="56" rx="16" ry="16" fill="%s"/>' % INK)
    p.anchor("throttle", "Throttle", "lever", 440, 263, 45, "s")
    p.button("btn-1", "1", 630, 230, "n")
    p.button("btn-2", "2", 760, 200, "n")
    p.button("btn-3", "3", 630, 360, "s")
    p.button("btn-4", "4", 760, 330, "s")
    p.coin_start()
    return p


def panels():
    return [arcade(1), arcade(2), arcade(3), arcade(4), twinstick(), dial(), trackball(), lightgun(), driving(),
            flight()]


# The existing panels' geometry, for the test that the label rules are theirs.
def reference_panels():
    a6 = Panel("arcade6", "Arcade panel: stick and six buttons")
    a6.stick("stick-l", "Stick", 220, 270, "w")
    for i, (x, y) in enumerate(((520, 230), (650, 200), (780, 200))):
        a6.button("btn-%d" % (i + 1), str(i + 1), x, y, "n")
    for i, (x, y) in enumerate(((520, 360), (650, 330), (780, 330))):
        a6.button("btn-%d" % (i + 4), str(i + 4), x, y, "s")
    a6.coin_start()
    neo = Panel("neogeo", "Neo Geo style stick and four buttons")
    neo.stick("stick-l", "Stick", 220, 280, "w")
    for ident, name, x, y, side in (("btn-a", "A", 510, 330, "s"), ("btn-b", "B", 625, 290, "s"),
                                    ("btn-c", "C", 740, 265, "s"), ("btn-d", "D", 855, 255, "e")):
        neo.button(ident, name, x, y, side, r=50)
    neo.anchor("btn-select", "Select", "button", 560, 85, 35, "n")
    neo.anchor("btn-start", "Start", "button", 680, 85, 35, "n")
    return {"arcade6": a6, "neogeo": neo}


def write(nano_dir, check=False):
    ctl = os.path.join(nano_dir, "ps3xmb", "controllers")
    path = os.path.join(ctl, "controllers.json")
    with open(path, encoding="utf-8", newline="") as fh:
        text = fh.read()
    cat = json.loads(text)
    drawings = cat["drawings"]
    new = {}
    for k, v in drawings.items():
        new[k] = v
        if k == "neogeo":   # the arcade panels together
            for p in panels():
                new[p.id] = p.entry()
    for p in panels():
        new.setdefault(p.id, p.entry())
        new[p.id] = p.entry()
    cat["drawings"] = new
    out = json.dumps(cat, indent=1, ensure_ascii=False) + "\n"
    stale = []
    if out != text:
        stale.append(path)
    svgs = {os.path.join(ctl, "svg", p.id + ".svg"): p.svg() for p in panels()}
    for f, s in svgs.items():
        try:
            with open(f, encoding="utf-8", newline="") as fh:
                if fh.read() == s:
                    continue
        except OSError:
            pass
        stale.append(f)
    if check:
        return stale
    for f, s in svgs.items():
        with open(f, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(s)
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(out)
    return stale


def main(argv):
    check = argv[1:2] == ["--check"]
    args = argv[2:] if check else argv[1:]
    if len(args) != 1:
        sys.exit(__doc__)
    stale = write(args[0], check)
    if check and stale:
        print("arcade_panels: out of date: " + ", ".join(stale))
        return 1
    print("arcade_panels: %s %d drawings" % ("checked" if check else "wrote", len(panels())))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
