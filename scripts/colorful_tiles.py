#!/usr/bin/env python3
"""Makes the "Colorful Tiles" ES-DE theme from a prepared Colorful (Simplified) tree.

Usage: colorful_tiles.py COLORFUL_DIR OUT   (OUT must not exist)

The system view is a grid of the platforms' pictures in place of Colorful's one-picture carousel: columns x
rows 3x2 on 4:3, 2x3 on 1:1 and 4x2 on 16:9 and 16:10; other screens take the nearest of these (the theme
engine's own choice of aspect ratio). Everything else is Colorful's, under its license (CC BY-NC-SA 2.0).
Files that do not change are hard links where the file system allows it, so they take no room twice.
"""
import os
import re
import shutil
import sys

# The grid's band, as parts of the screen: under the system's name, above the help bar.
LEFT, TOP, WIDTH, HEIGHT = 0.03, 0.125, 0.94, 0.785
SPACING = 0.012      # between tiles, as a part of the screen's width and of its height
SCALE = 1.06         # the selected tile
# aspect ratio -> (the Colorful layout file it starts from, columns, rows)
LAYOUTS = {
    "4:3": ("aspect-ratio-4-3.xml", 3, 2),
    "3:2": ("aspect-ratio-16-10.xml", 3, 2),   # nearer 4:3 than 16:9
    "1:1": ("aspect-ratio-1-1.xml", 2, 3),
    "16:10": ("aspect-ratio-16-10.xml", 4, 2),
    "16:9": ("aspect-ratio-16-9.xml", 4, 2),
}


def layout_name(aspect):
    return "aspect-ratio-%s.xml" % aspect.replace(":", "-")


def item_size(length, count):
    """A tile's side so that COUNT of them, the gaps and the selected one's growth fill LENGTH."""
    return (length - (count - 1) * SPACING) / (count + SCALE - 1.0)


def grid_geometry(columns, rows):
    # Rounded down, and the band a hair larger: the engine must still fit the last column and row.
    w = int(item_size(WIDTH, columns) * 10000) / 10000.0
    h = int(item_size(HEIGHT, rows) * 10000) / 10000.0
    band_w = w * (columns + SCALE - 1.0) + (columns - 1) * SPACING + 0.0005
    band_h = h * (rows + SCALE - 1.0) + (rows - 1) * SPACING + 0.0005
    return w, h, band_w, band_h


def grid_position(columns, rows):
    w, h, band_w, band_h = grid_geometry(columns, rows)
    return (
        '<grid name="\n         system-grid\n         ">\n'
        "         <pos>%.4f %.4f</pos>\n"
        "         <size>%.4f %.4f</size>\n"
        "         <itemSize>%.4f %.4f</itemSize>\n"
        "      </grid>" % (LEFT, TOP, band_w, band_h, w, h)
    )


# The tile backdrop is Thimsy Blue and the highlight Thimsy Red, the defaults of Theme Settings >
# Background Colour and Colour; Nano draws both from those settings (NanoEsdePlatforms.h), so these
# values are what another ES-DE shows. The art is fitted into 90% of the tile, a margin on every side;
# Nano trims the pictures' transparent padding first, so the content itself reaches that 90%.
GRID_LOOK = """<grid name="
         system-grid
         ">
         <origin>0 0</origin>
         <itemScale>%s</itemScale>
         <itemSpacing>%s %s</itemSpacing>
         <staticImage>./_inc/systems/images/${system.theme}.webp</staticImage>
         <defaultImage>./_inc/systems/images/_default.webp</defaultImage>
         <backgroundColor>1a1a2e</backgroundColor>
         <backgroundCornerRadius>0.012</backgroundCornerRadius>
         <selectorColor>ca1b22</selectorColor>
         <imageRelativeScale>0.9</imageRelativeScale>
         <selectorCornerRadius>0.012</selectorCornerRadius>
         <selectorLayer>middle</selectorLayer>
         <textColor>ffffff</textColor>
         <zIndex>1</zIndex>
      </grid>""" % (SCALE, SPACING, SPACING)

CAROUSEL = re.compile(r'<carousel name="\s*system-carousel\s*">.*?</carousel>', re.S)


def replace_once(path, pattern, text, content):
    content, n = pattern.subn(lambda _: text, content)
    if n != 1:
        sys.exit("%s: found %d of %s, not one" % (path, n, pattern.pattern))
    return content


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def write(path, content):
    # A new file in the link's place: the source tree must not change.
    if os.path.exists(path):
        os.remove(path)
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(content)


def link_or_copy(src, dst):
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)


def build(source, out):
    if os.path.exists(out):
        sys.exit("%s already exists" % out)
    shutil.copytree(source, out, copy_function=link_or_copy)
    bases = {base: read(os.path.join(source, base)) for base, _, _ in LAYOUTS.values()}
    for aspect, (base, columns, rows) in LAYOUTS.items():
        content = replace_once(base, CAROUSEL, grid_position(columns, rows), bases[base])
        write(os.path.join(out, layout_name(aspect)), content)

    theme = os.path.join(out, "theme.xml")
    content = replace_once(theme, CAROUSEL, GRID_LOOK, read(theme))
    block = '<aspectRatio name="3:2">\n      <include>./aspect-ratio-3-2.xml</include>\n   </aspectRatio>\n   '
    content = replace_once(theme, re.compile(r'(?=<aspectRatio name="4:3">)'), block, content)
    write(theme, content)

    caps = os.path.join(out, "capabilities.xml")
    content = replace_once(caps, re.compile(r"<themeName>.*?</themeName>"),
                           "<themeName>Colorful Tiles</themeName>", read(caps))
    content = replace_once(caps, re.compile(r"(?=<aspectRatio>4:3</aspectRatio>)"),
                           "<aspectRatio>3:2</aspectRatio>\n   ", content)
    write(caps, content)

    readme = os.path.join(out, "README.md")
    write(readme, read(readme) + """
## Colorful Tiles

This copy of Colorful (Simplified), by the Thimsy OS project under the same CC BY-NC-SA 2.0 license,
shows the platforms as a grid of tiles (`scripts/colorful_tiles.py` in Thimsy OS).
""")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: colorful_tiles.py COLORFUL_DIR OUT")
    build(sys.argv[1], sys.argv[2])
