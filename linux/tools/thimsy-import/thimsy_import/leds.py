"""device.json's RGB LED block from ROCKNIX's facts (RGB-LED; DECISIONS.md CU-RGB-LED).

ROCKNIX marks the devices whose stick LEDs it drives with a quirk fact,

    DEVICE_ANALOG_STICKS_LED_CONTROL="true"

and drives them from user space; its device trees describe what the kernel sees of them. This
module turns the two into the leds block thimsy-session's Leds module reads
(linux/schema/device.d/leds.schema.json):

  - a device tree node with color = <LED_COLOR_ID_RGB> or <LED_COLOR_ID_MULTI> that is not a GPIO
    switch is a multicolor LED class node the kernel drives: backend "multicolor", every such node
    in one zone named "all" (which node sits under which stick is a Phase 0 fact);
  - a GPIO LED with an RGB colour (the H700 devices' led-rgb on PI7) cannot show a colour: it is the
    LED controller's supply, the block's "power";
  - with no multicolor node, the colours go over the controller's UART, whose facts (the port, the
    rate, the frame) ROCKNIX's quirk does not carry: backend "pending", with the power node and the
    quirk as its source. Nothing drives a pending block (Cap::Leds stays false) until a board file
    fills it in after the Phase 0 check (TODO.md, RGB-LED).

Text is scanned, not compiled, as dts.py does. An LED's sysfs name is the kernel's
led_compose_name(): the label when there is one, else "<color>:<function>" (and "-<n>" for a
function-enumerator). Nothing is written for a device without the quirk.
"""

from __future__ import annotations

import re
from collections import OrderedDict

QUIRK = "DEVICE_ANALOG_STICKS_LED_CONTROL"
SOURCE = "rocknix:" + QUIRK

# The kernel's led_colors[] names for the LED_COLOR_ID_* constants (include/dt-bindings/leds/common.h).
_COLOURS = {
    "WHITE": "white", "RED": "red", "GREEN": "green", "BLUE": "blue", "AMBER": "amber",
    "VIOLET": "violet", "YELLOW": "yellow", "IR": "ir", "MULTI": "multicolor", "RGB": "rgb",
    "PURPLE": "purple", "ORANGE": "orange", "PINK": "pink", "CYAN": "cyan", "LIME": "lime",
}
_NODE_OPEN = re.compile(r"(?:^|[;{}\s])([A-Za-z0-9_,.@+-]+)\s*\{")
_COLOR = re.compile(r"^\s*color\s*=\s*<\s*(?:LED_COLOR_ID_([A-Z]+)|(\d+))\s*>\s*;", re.M)
_FUNCTION = re.compile(r'^\s*function\s*=\s*(?:LED_FUNCTION_([A-Z0-9_]+)|"([^"]+)")\s*;', re.M)
_ENUMERATOR = re.compile(r"^\s*function-enumerator\s*=\s*<\s*(\d+)\s*>\s*;", re.M)
_LABEL = re.compile(r'^\s*label\s*=\s*"([^"]+)"\s*;', re.M)
_GPIOS = re.compile(r"^\s*gpios\s*=", re.M)
# The numeric LED_COLOR_ID_* values, for a tree that writes the number.
_COLOUR_IDS = ["white", "red", "green", "blue", "amber", "violet", "yellow", "ir", "multicolor", "rgb",
               "purple", "orange", "pink", "cyan", "lime"]


def _true(v: str | None) -> bool:
    return (v or "").strip().lower() in ("true", "yes", "1")


def _strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def _nodes(text: str):
    """(name, own properties text, has children) for every node, children's bodies left out."""
    out = []
    for m in _NODE_OPEN.finditer(text):
        start = m.end()
        depth, i = 1, start
        own = []
        last = start
        has_children = False
        while i < len(text) and depth > 0:
            ch = text[i]
            if ch == "{":
                if depth == 1:
                    own.append(text[last:i])
                    has_children = True
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 1:
                    last = i + 1
                elif depth == 0:
                    own.append(text[last:i])
            i += 1
        out.append((m.group(1), "".join(own), has_children))
    return out


def _colour(props: str) -> str | None:
    found = _COLOR.findall(props)
    if not found:
        return None
    name, number = found[-1]
    if name:
        return _COLOURS.get(name)
    n = int(number)
    return _COLOUR_IDS[n] if n < len(_COLOUR_IDS) else None


def sysfs_name(props: str) -> str | None:
    """The LED class name the kernel gives a node: its label, or <color>:<function>[-<n>]."""
    label = _LABEL.findall(props)
    if label:
        return label[-1]
    colour = _colour(props)
    fn = _FUNCTION.findall(props)
    function = ""
    if fn:
        macro, literal = fn[-1]
        function = literal or macro.lower()
    enum = _ENUMERATOR.findall(props)
    if function and enum:
        function = "%s-%s" % (function, enum[-1])
    if colour is None and not function:
        return None
    return "%s:%s" % (colour or "", function)


def rgb_nodes(dts_text: str) -> tuple:
    """(multicolor node names, GPIO RGB switch names) in the device tree's order."""
    multi, switches = [], []
    for _name, props, _children in _nodes(_strip_comments(dts_text or "")):
        colour = _colour(props)
        if colour not in ("rgb", "multicolor"):
            continue
        name = sysfs_name(props)
        if not name:
            continue
        (switches if _GPIOS.search(props) else multi).append(name)
    return multi, switches


def block_for(facts: dict, dts_text: str):
    """(leds block, note) for a device, or (None, None) when ROCKNIX does not drive its stick LEDs."""
    if not _true(facts.get(QUIRK)):
        return None, None
    multi, switches = rgb_nodes(dts_text)
    power = "/sys/class/leds/" + switches[0] if switches else None
    if multi:
        block = OrderedDict([("backend", "multicolor")])
        if power:
            block["power"] = power
        block["zones"] = [OrderedDict([("name", "all"),
                                       ("nodes", ["/sys/class/leds/" + n for n in multi])])]
        note = ("RGB-LED: %s; the device tree's multicolor LED nodes in one zone: which sits under which "
                "stick, and the colour order, wait for Phase 0" % QUIRK)
        return block, note
    block = OrderedDict([("backend", "pending")])
    if power:
        block["power"] = power
    block["source"] = SOURCE
    note = ("RGB-LED: %s, and no multicolor LED in the device tree: ROCKNIX drives the stick LEDs from user "
            "space (a controller on a UART). The port, rate, frame, LED count and colour order wait for "
            "Phase 0 (TODO.md, RGB-LED); until a board file fills them in, nothing drives the LEDs%s"
            % (QUIRK, "; power: the device tree's GPIO LED with an RGB colour" if power else ""))
    return block, note


def apply_to_device(doc: dict, facts: dict, notes: dict, dts_text: str) -> None:
    """Adds the leds block (and its note) to a device document when ROCKNIX drives its stick LEDs.
    A list of plain LEDs the quirks gave (DEVICE_LED_*) is replaced, and named in the note."""
    block, note = block_for(facts, dts_text)
    if block is None:
        return
    old = doc.get("leds")
    if isinstance(old, list) and old:
        note += "; replaced the plain LED list %s" % ", ".join(x.get("name", "?") for x in old)
    doc["leds"] = block
    notes["/leds"] = note
