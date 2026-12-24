#!/usr/bin/env python3
"""Turns the Thimsy logo into the Settings app's Android vector drawable.

  make_vector_icon.py LOGO_SVG DRAWABLE_XML

LOGO_SVG is installer/app/tool/thimsy.svg, the canonical Thimsy logo: one path of
straight lines (M, L and Z), filled even-odd. DRAWABLE_XML is written as
packages/apps/Settings/res/drawable/ic_gammaos_toolbox.xml, the icon of the
Settings > Handheld settings entry. The file name stays the old one because the
layout (res/xml/handheld_dashboard_fragment.xml) refers to it; the drawing is the
Thimsy logo, no longer GammaOS's cube "G".

The logo is scaled to fit a 24x24 viewport with a 1 unit margin and centred. The
colour stays white with android:tint, so Settings tints it like every other icon.
Standard library only; the output is the same on every run.
"""
import re
import sys

VIEWPORT = 24
MARGIN = 1.0
FLATNESS = 0.01      # viewport units; far below one pixel at any density


def read_polygons(svg):
    text = open(svg, encoding="utf-8").read()
    paths = re.findall(r'<path\b[^>]*\bd="([^"]*)"', text)
    if len(paths) != 1:
        sys.exit(f"{svg}: expected one path, found {len(paths)}")
    polygons, current = [], []
    for cmd, args in re.findall(r"([A-Za-z])([^A-Za-z]*)", paths[0]):
        nums = [float(n) for n in re.findall(r"-?\d*\.?\d+(?:[eE][-+]?\d+)?", args)]
        if cmd in "ML":
            if cmd == "M" and current:
                polygons.append(current)
                current = []
            current += list(zip(nums[0::2], nums[1::2]))
        elif cmd in "Zz":
            if current:
                polygons.append(current)
            current = []
        else:
            sys.exit(f"{svg}: unsupported path command {cmd}")
    if current:
        polygons.append(current)
    return polygons


def simplify(pts):
    """Drops points that lie within FLATNESS of the line between their neighbours."""
    out = list(pts)
    changed = True
    while changed and len(out) > 3:
        changed = False
        for i in range(len(out)):
            a, b, c = out[i - 1], out[i], out[(i + 1) % len(out)]
            dx, dy = c[0] - a[0], c[1] - a[1]
            length = (dx * dx + dy * dy) ** 0.5
            off = abs(dx * (b[1] - a[1]) - dy * (b[0] - a[0])) / length if length else 0
            if off < FLATNESS:
                del out[i]
                changed = True
                break
    return out


def path_data(polygons):
    """The logo's path scaled into the viewport, centred, two decimals."""
    xs = [x for p in polygons for x, _ in p]
    ys = [y for p in polygons for _, y in p]
    width, height = max(xs) - min(xs), max(ys) - min(ys)
    scale = (VIEWPORT - 2 * MARGIN) / max(width, height)
    ox = (VIEWPORT - width * scale) / 2 - min(xs) * scale
    oy = (VIEWPORT - height * scale) / 2 - min(ys) * scale
    parts = []
    for p in polygons:
        pts = []
        for x, y in p:
            pt = (round(x * scale + ox, 2), round(y * scale + oy, 2))
            if not pts or pts[-1] != pt:     # two points that round together are one
                pts.append(pt)
        if len(pts) > 1 and pts[0] == pts[-1]:
            pts.pop()
        pts = simplify(pts)
        if len(pts) < 3:
            continue
        parts.append("M " + " L ".join(f"{x:g},{y:g}" for x, y in pts) + " Z")
    return " ".join(parts)


def drawable(polygons):
    return f"""<?xml version="1.0" encoding="utf-8"?>
<!--
     Thimsy logo, drawn from installer/app/tool/thimsy.svg by
     tools/branding/make_vector_icon.py. Do not edit by hand.
     SPDX-License-Identifier: Apache-2.0
-->
<vector xmlns:android="http://schemas.android.com/apk/res/android"
    android:width="{VIEWPORT}dp"
    android:height="{VIEWPORT}dp"
    android:viewportWidth="{VIEWPORT}"
    android:viewportHeight="{VIEWPORT}"
    android:tint="?android:attr/colorControlNormal">
    <path
        android:fillColor="@android:color/white"
        android:fillType="evenOdd"
        android:pathData="{path_data(polygons)}" />
</vector>
"""


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__.split("\n\n")[1])
    with open(sys.argv[2], "w", encoding="utf-8", newline="\n") as f:
        f.write(drawable(read_polygons(sys.argv[1])))


if __name__ == "__main__":
    main()
