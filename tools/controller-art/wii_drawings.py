#!/usr/bin/env python3
"""The Wii drawings of Nano's button map (wiictl53): the Wii Remote on its own, held upright and held
sideways, and the Classic Controller. "wii" (the Wii Remote and Nunchuk) is the existing drawing.

usage: wii_drawings.py NANO_DIR          writes NANO_DIR/ps3xmb/controllers/svg/<id>.svg and the
                                         drawings' entries in NANO_DIR/ps3xmb/controllers/controllers.json
       wii_drawings.py --check NANO_DIR  exits 1 when either differs from what this script writes

Each follows the anchor contract of button_map_overlay_plan.md §6.3, as arcade_panels.py does: every
control Nano labels is a shape whose id is its anchor id, in the two tones only (#EDEDED ink, #2E2E2E
body), so the panel can light it; controllers.json gives each anchor's centre, radius, side and label
point in viewBox units (here the drawing's own units: no transform). A west or east label sits beside
the body at its anchor's height, pushed down to keep 58 units between labels on one side; north and
south labels are spread 180 units apart, centred on their anchors' mean. A d-pad direction shares its
d-pad's label.

Held sideways, the remote's top (the pointer end) is on the left, the D-pad under the left thumb and 1
and 2 on the right; "dpad-up" is the arrow that points up as it is held, which is the D-Pad/Up Dolphin
reads with its Sideways Wii Remote option on (it turns the D-pad itself).

The drawings are original works of the Thimsy OS project (CC BY-NC 4.0, ps3xmb/controllers/LICENSE,
ATTRIBUTION.md); this script is MIT, as the LICENSE says of the generator scripts.
"""

import json
import os
import sys

INK, BODY = "#EDEDED", "#2E2E2E"
GAP, BOX_W, BOX_H, SPREAD, STEP = 44, 170, 44, 180, 58


def r1(x):
    return round(x + 0.0, 1)


class Drawing:
    def __init__(self, ident, title, w, h, body):
        self.id, self.title, self.w, self.h, self.body = ident, title, w, h, body
        self.elems = []
        self.anchors = []   # (id, name, kind, x, y, r, side)
        self.label_at = {}  # id -> label point set by hand (the callout checks), outside the rule below

    def el(self, text):
        self.elems.append(text)

    def anchor(self, ident, name, kind, x, y, r, side):
        self.anchors.append((ident, name, kind, x, y, r, side))

    def button(self, ident, name, x, y, r, side):
        self.el('<circle id="%s" cx="%g" cy="%g" r="%g" fill="%s"/>' % (ident, x, y, r, INK))
        self.anchor(ident, name, "button", x, y, r, side)

    def small(self, ident, name, x, y, side, w=46, h=24):
        self.el('<rect id="%s" x="%g" y="%g" width="%g" height="%g" rx="12" ry="12" fill="%s"/>'
                % (ident, x - w / 2, y - h / 2, w, h, INK))
        self.anchor(ident, name, "button", x, y, max(w, h) / 2, side)

    def dpad(self, x, y, side, arm=51, span=150, up=(0, -1)):
        """A cross at (x, y); up: the direction (dx, dy) on the page that is the d-pad's Up."""
        a, s = arm / 2, span / 2
        pts = [(x - a, y - s), (x + a, y - s), (x + a, y - a), (x + s, y - a), (x + s, y + a), (x + a, y + a),
               (x + a, y + s), (x - a, y + s), (x - a, y + a), (x - s, y + a), (x - s, y - a), (x - a, y - a)]
        self.el('<polygon id="dpad" points="%s" fill="%s"/>' % (" ".join("%g,%g" % p for p in pts), INK))
        self.anchor("dpad", "D-pad", "dpad", x, y, r1(s * 0.95), side)
        ux, uy = up
        dirs = {"up": (ux, uy), "down": (-ux, -uy), "left": (uy, -ux), "right": (-uy, ux)}
        for name, (dx, dy) in dirs.items():
            cx, cy = x + dx * (s - 20), y + dy * (s - 20)
            # An arrow pointing outwards, in the body's tone.
            tip = (cx + dx * 11, cy + dy * 11)
            b1 = (cx - dx * 4 + dy * 9, cy - dy * 4 - dx * 9)
            b2 = (cx - dx * 4 - dy * 9, cy - dy * 4 + dx * 9)
            self.el('<polygon id="dpad-%s" points="%g,%g %g,%g %g,%g" fill="%s"/>' % (name, tip[0], tip[1], b1[0], b1[1],
                                                                                    b2[0], b2[1], BODY))
            self.anchor("dpad-" + name, "D-pad " + name.capitalize(), "dpad-dir", r1(x + dx * (s - 26)),
                        r1(y + dy * (s - 26)), 24.2, side)

    def stick(self, ident, name, x, y, side):
        self.el('<circle cx="%g" cy="%g" r="88" fill="none" stroke="%s" stroke-width="8"/>' % (x, y, INK))
        self.el('<circle id="%s" cx="%g" cy="%g" r="58" fill="%s"/>' % (ident, x, y, INK))
        self.el('<circle cx="%g" cy="%g" r="30" fill="none" stroke="%s" stroke-width="7"/>' % (x, y, BODY))
        self.anchor(ident, name, "stick", x, y, 58, side)

    def svg(self):
        return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" width="%d" height="%d">\n<g>\n'
                % (self.w, self.h, self.w, self.h) + "".join(e + "\n" for e in self.elems) + "</g></svg>\n")

    def entry(self):
        left, top, right, bottom = self.body
        out = []
        for ident, name, kind, x, y, r, side in self.anchors:
            out.append({"id": ident, "name": name, "kind": kind, "x": r1(x), "y": r1(y), "r": r1(r), "side": side})
        labels = {}
        for side in ("w", "e"):
            last = None
            for a in sorted((a for a in out if a["side"] == side and a["kind"] != "dpad-dir" and a["id"] not in self.label_at),
                            key=lambda a: a["y"]):
                ly = a["y"] if last is None else max(a["y"], last + STEP)
                labels[a["id"]] = [r1(left - GAP if side == "w" else right + GAP), r1(ly)]
                last = ly
        for side in ("n", "s"):
            group = [a for a in out if a["side"] == side and a["kind"] != "dpad-dir" and a["id"] not in self.label_at]
            if not group:
                continue
            mean = sum(a["x"] for a in group) / len(group)
            for i, a in enumerate(sorted(group, key=lambda a: a["x"])):
                labels[a["id"]] = [r1(mean + (i - (len(group) - 1) / 2.0) * SPREAD), r1(top - GAP if side == "n" else bottom + GAP)]
        labels.update({k: [r1(v[0]), r1(v[1])] for k, v in self.label_at.items()})
        for a in out:
            a["label"] = labels["dpad" if a["kind"] == "dpad-dir" else a["id"]]
        sides = {a["side"] for a in out}
        lys = [a["label"][1] for a in out]
        bounds = [r1(left - GAP - BOX_W), r1(min([0] + [top - GAP - BOX_H] * ("n" in sides))),
                  r1(right + GAP + BOX_W), r1(max([self.h, max(lys) + BOX_H] + [bottom + GAP + BOX_H] * ("s" in sides)))]
        return {
            "file": "svg/%s.svg" % self.id,
            "title": self.title,
            "viewBox": [0, 0, self.w, self.h],
            "aspect": round(self.w / self.h, 4),
            "body": [r1(b) for b in self.body],
            "labelMode": "fixed",
            "labelBounds": bounds,
            "aspectWithLabels": round((bounds[2] - bounds[0]) / (bounds[3] - bounds[1]), 4),
            "anchors": out,
        }


def frame(d, x, y, w, h, rx):
    """The body: an ink outline and the body's fill (id "body")."""
    d.el('<rect x="%g" y="%g" width="%g" height="%g" rx="%g" ry="%g" fill="%s" stroke="%s" stroke-width="28" '
         'stroke-linejoin="round"/>' % (x, y, w, h, rx, rx, INK, INK))
    d.el('<rect id="body" x="%g" y="%g" width="%g" height="%g" rx="%g" ry="%g" fill="%s"/>' % (x, y, w, h, rx, rx, BODY))


def wii_remote():
    d = Drawing("wii_remote", "Wii Remote held upright", 440, 1000, [86, 6, 334, 994])
    # B, the trigger underneath, peeks out on the right.
    d.el('<rect id="btn-b" x="300" y="260" width="62" height="170" rx="28" ry="28" fill="%s"/>' % INK)
    frame(d, 100, 20, 220, 960, 100)
    d.anchor("btn-b", "B", "shoulder", 345, 345, 33, "e")
    d.el('<rect x="150" y="40" width="120" height="20" rx="10" ry="10" fill="%s"/>' % INK)   # the pointer's window
    d.dpad(210, 170, "w")
    d.button("btn-a", "A", 210, 345, 54, "w")
    d.button("btn-minus", "-", 145, 540, 22, "w")
    d.button("btn-home", "Home", 210, 540, 27, "e")
    d.button("btn-plus", "+", 275, 540, 22, "e")
    d.button("btn-1", "1", 210, 770, 38, "w")
    d.button("btn-2", "2", 210, 870, 38, "e")
    for i in range(4):   # the player lights
        d.el('<rect x="%g" y="940" width="22" height="10" fill="%s"/>' % (156 + i * 30, INK))
    return d


def wii_sideways():
    d = Drawing("wii_sideways", "Wii Remote held sideways", 1000, 440, [6, 86, 994, 334])
    # The remote turned a quarter left: its top (the pointer end) on the left, B (underneath) peeking out
    # at the top edge.
    d.el('<rect id="btn-b" x="260" y="78" width="170" height="62" rx="28" ry="28" fill="%s"/>' % INK)
    frame(d, 20, 100, 960, 220, 100)
    d.anchor("btn-b", "B", "shoulder", 345, 95, 33, "n")
    d.el('<rect x="40" y="150" width="20" height="120" rx="10" ry="10" fill="%s"/>' % INK)   # the pointer's window
    d.dpad(170, 210, "w")   # the arrow pointing up as it is held is Dolphin's sideways D-Pad/Up
    d.button("btn-a", "A", 345, 210, 54, "s")
    d.button("btn-plus", "+", 540, 145, 22, "n")
    d.button("btn-home", "Home", 540, 210, 27, "n")
    d.button("btn-minus", "-", 540, 275, 22, "s")
    d.button("btn-1", "1", 770, 210, 38, "s")
    d.button("btn-2", "2", 870, 210, 38, "e")
    for i in range(4):
        d.el('<rect x="940" y="%g" width="10" height="22" fill="%s"/>' % (156 + i * 30, INK))
    return d


def wii_classic():
    d = Drawing("wii_classic", "Classic Controller", 1000, 600, [6, 66, 994, 554])
    # Shoulders: ZL and ZR outside, L and R inside (the Classic Controller Pro's).
    d.el('<rect id="btn-zl" x="70" y="34" width="170" height="70" rx="30" ry="30" fill="%s"/>' % INK)
    d.el('<rect id="btn-zr" x="760" y="34" width="170" height="70" rx="30" ry="30" fill="%s"/>' % INK)
    d.el('<rect id="btn-l" x="250" y="50" width="150" height="56" rx="26" ry="26" fill="%s"/>' % INK)
    d.el('<rect id="btn-r" x="600" y="50" width="150" height="56" rx="26" ry="26" fill="%s"/>' % INK)
    d.anchor("btn-zl", "ZL", "shoulder", 155, 69, 40, "n")
    d.anchor("btn-l", "L", "shoulder", 325, 78, 30, "n")
    d.anchor("btn-r", "R", "shoulder", 675, 78, 30, "n")
    d.anchor("btn-zr", "ZR", "shoulder", 845, 69, 40, "n")
    frame(d, 20, 80, 960, 460, 150)
    d.dpad(200, 250, "w")
    d.button("btn-x", "X", 800, 175, 42, "e")
    d.button("btn-a", "A", 890, 260, 42, "e")
    d.button("btn-b", "B", 800, 345, 42, "s")
    d.button("btn-y", "Y", 710, 260, 42, "e")
    d.small("btn-minus", "-", 420, 220, "w")
    d.button("btn-home", "Home", 500, 220, 24, "w")
    d.small("btn-plus", "+", 580, 220, "n")
    # Label points searched against the layout (review 2026-12-16: from the rule, B's line ran over A,
    # Y's over X, and -, Home and + below ran over the sticks): B below, Y above A's height, - and Home
    # on the left, + above.
    d.label_at = {"btn-b": (575, 598), "btn-y": (1038, 287), "btn-minus": (-38, 112), "btn-home": (-38, 436),
                  "btn-plus": (445, 22)}
    d.stick("stick-l", "Left stick", 330, 420, "s")
    d.stick("stick-r", "Right stick", 670, 420, "s")
    return d


def drawings():
    return [wii_remote(), wii_sideways(), wii_classic()]


def write(nano_dir, check=False):
    ctl = os.path.join(nano_dir, "ps3xmb", "controllers")
    path = os.path.join(ctl, "controllers.json")
    with open(path, encoding="utf-8", newline="") as fh:
        text = fh.read()
    cat = json.loads(text)
    new = {}
    for k, v in cat["drawings"].items():
        if k in {d.id for d in drawings()}:
            continue
        new[k] = v
        if k == "wii":   # the Wii drawings together
            for d in drawings():
                new[d.id] = d.entry()
    for d in drawings():
        new.setdefault(d.id, d.entry())
    cat["drawings"] = new
    # The Wii's drawing is the Wii Remote and Nunchuk; the reader picks the others (no "alt").
    wii = cat["systems"].get("wii", {})
    wii.pop("alt", None)
    wii.pop("note", None)
    out = json.dumps(cat, indent=1, ensure_ascii=False) + "\n"
    stale = [path] if out != text else []
    svgs = {os.path.join(ctl, "svg", d.id + ".svg"): d.svg() for d in drawings()}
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
        print("wii_drawings: out of date: " + ", ".join(stale))
        return 1
    print("wii_drawings: %s %d drawings" % ("checked" if check else "wrote", len(drawings())))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
