#!/usr/bin/env python3
"""Does another emulator number a game's buttons as MAME 0.289 does? A check by position, never by
name (arcade_controls_plan.md §15.6; the owner, 2026-12-02: "verify per set by position").

Each side is where it reads player 1's inputs: {key: [(unit, bit)]}, key a button number k or "up",
"down", "left", "right", "coin", "start"; unit a MAME port tag, a MAME 0.78 port ("#n") or a
FinalBurn Neo variable ("CpsInp001", "DrvJoy1"); bit the bit's position in it. Button k of the other
emulator is MAME's button k when it is read from the same bit of the same port: the other side's
unit is tied to MAME's port either by a reviewed table (Capcom's CPS-1 and CPS-2, merge.py
FBNEO_NAMES_HW) or by player 1's joystick, coin and start, which both read from that unit at the
same bit positions (at least two of them, all agreeing). order_map gives, for each of the other
emulator's buttons, MAME's button on the same bit (Thimsy's names are reordered by it); same_order
asks for the same numbers (FinalBurn Neo's names under MAME). Nothing is guessed: a button whose unit
is not tied, or whose bit is none of MAME's buttons, fails the check, and so does a game whose
buttons are not 1..N on both sides.
"""

ANCHORS = ("up", "down", "left", "right", "coin", "start")


def bit_of(mask):
    """The position of a one-bit mask, None for any other."""
    if not isinstance(mask, int) or mask <= 0 or mask & (mask - 1):
        return None
    return mask.bit_length() - 1


def from_masks(where):
    """{key: [(tag, mask)]} (mame_portnames, mame078_ports) -> {key: [(tag, bit)]}; None for a key
    read from more than one place or not from one bit."""
    out = {}
    for key, places in where.items():
        places = list(places)
        if len(places) != 1:
            out[key] = None
            continue
        tag, mask = places[0]
        b = bit_of(mask)
        out[key] = [(tag, b)] if b is not None else None
    return out


def from_fbneo(inputs):
    """fbneo_src.player1_inputs -> {key: [(variable, bit)]}."""
    return {k: ([v] if v else None) for k, v in inputs.items()}


def tie_units(other, mame):
    """{other unit: (MAME tag, shift)} from the anchors (joystick, coin, start): a unit is tied when
    two or more anchors read from it and each sits in one MAME port at its bit + shift."""
    seen = {}
    for key in ANCHORS:
        a, b = other.get(key), mame.get(key)
        if not a or not b:
            continue
        (unit, bit), (tag, mbit) = a[0], b[0]
        seen.setdefault(unit, []).append((tag, mbit - bit))
    out = {}
    for unit, ties in seen.items():
        if len(ties) >= 2 and len(set(ties)) == 1:
            out[unit] = ties[0]
    return out


def order_map(other, mame, n, units=None):
    """({k: MAME's button number} for the other emulator's buttons 1..n, "") when each is read from
    the bit of one of MAME's buttons 1..n, one to one; (None, why) else. units: a reviewed
    {unit: (tag, shift)}; without it, tie_units."""
    if n < 1:
        return None, "no buttons"
    keys_o = sorted(k for k in other if isinstance(k, int))
    keys_m = sorted(k for k in mame if isinstance(k, int))
    if keys_o != list(range(1, n + 1)) or keys_m != list(range(1, n + 1)):
        return None, "buttons not 1..%d on both sides" % n
    if units is None:
        units = tie_units(other, mame)
    where = {}
    for k in range(1, n + 1):
        b = mame.get(k)
        if not b:
            return None, "MAME's button %d is not one bit" % k
        where[b[0]] = k
    out = {}
    for k in range(1, n + 1):
        a = other.get(k)
        if not a:
            return None, "button %d is not one bit" % k
        unit, bit = a[0]
        if unit not in units:
            return None, "button %d: %s is not tied to a MAME port" % (k, unit)
        tag, shift = units[unit]
        if (tag, bit + shift) not in where:
            return None, "button %d: %s bit %d is none of MAME's buttons" % (k, unit, bit)
        out[k] = where[(tag, bit + shift)]
    if sorted(out.values()) != list(range(1, n + 1)):
        return None, "two buttons on one of MAME's"
    return out, ""


def same_order(other, mame, n, units=None):
    """(True, "") when buttons 1..n of the other emulator are MAME's buttons 1..n at the same bits,
    else (False, why)."""
    m, why = order_map(other, mame, n, units)
    if m is None:
        return False, why
    if any(k != v for k, v in m.items()):
        return False, "numbered differently: %s" % ", ".join("%d is MAME's %d" % kv for kv in sorted(m.items()) if kv[0] != kv[1])
    return True, ""
