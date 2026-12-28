#!/usr/bin/env python3
"""Puts RetroArch's menu on L1 + R1 + Start + Select in the image's retroarch.cfg.

  ra_menu_combo.py CFG

The payload's config has Select as RetroArch's hotkey button (input_enable_hotkey_btn 109) and hotkeys of
RetroArch's own on Select and another button. RetroArch stops reading the pad a moment after its hotkey button
goes down, so a menu combo with Select in it does not open the menu (docs/linux/DECISIONS.md
CU-ARCD-RA-MENU-3). So the combo becomes 3, the hotkey button goes, and with it every pad hotkey of RetroArch's:
without the hotkey button each would fire on its own in a game. Two of them go to a button no pad has instead
of "nul", which would let a controller's autoconfig profile bring its own (BLOCKED). Its keyboard keys, which
Thimsy's own hotkeys press, stay. The config is marked as settled, so Nano leaves it to the user from then on. Nano does the
same once to an install that is there already (NanoRaConfig.cpp raMenuComboOnce).
"""

import re
import sys

COMBO = "input_menu_toggle_gamepad_combo"
HOTKEY_BUTTON = "input_enable_hotkey_btn"
MARK = "thimsy_menu_combo_set"   # NanoRaConfig.h kRaMenuSetKey
# The pad hotkeys the payload has, and the trigger axes the state ones may be on: what Nano takes for
# Thimsy's own on an install that is there already (NanoRaConfig.cpp kRaShippedHotkeys has the same table).
SHIPPED = (("input_enable_hotkey_btn", "109"), ("input_toggle_fast_forward_btn", "103"), ("input_rewind_btn", "97"),
           ("input_save_state_btn", "105"), ("input_save_state_axis", "+7"),
           ("input_load_state_btn", "104"), ("input_load_state_axis", "+6"),
           ("input_toggle_slowmotion_btn", "102"), ("input_toggle_statistics_btn", "96"),
           ("input_fps_toggle_btn", "99"), ("input_screenshot_btn", "100"), ("input_shader_toggle_btn", "107"),
           ("input_shader_next_axis", "+2"), ("input_shader_prev_axis", "-2"),
           ("input_menu_toggle_btn", "189"), ("input_exit_emulator_btn", "190"))
# RetroArch takes a "nul" hotkey from the controller's autoconfig profile, and those bring a menu button (74 of
# them) and a fast forward button: on their own in a game now. NanoRaConfig.h kRaBlockedHotkeys, kRaNoButton.
BLOCKED = ("input_menu_toggle_btn", "input_toggle_fast_forward_btn")
NO_BUTTON = "1000"
# L1, R1, Start and Select, as Android's key codes.
COMBO_BUTTONS = ("102", "103", "108", "109")
LINE = re.compile(r'^\s*([^=#;\s][^=]*?)\s*=\s*"?([^"\r\n]*?)"?\s*(?:#.*)?$')


def setting(line):
    m = LINE.match(line.rstrip("\r\n"))
    return (m.group(1), m.group(2)) if m else (None, None)


def pad_hotkey(key):
    """A hotkey of RetroArch's own, or its hotkey button, on a pad's button or axis or a mouse button."""
    return bool(re.fullmatch(r"input_(?!player)\w+_(?:btn|axis|mbtn)", key))


def bound(value):
    return value not in ("", "nul", NO_BUTTON)


def set_up(text):
    """The config's text with the menu combo set, and the hotkeys taken out ("key = value")."""
    want = dict([(COMBO, "3")] + [(key, NO_BUTTON) for key in BLOCKED] + [(MARK, "true")])
    out, seen, gone = [], set(), []
    for line in text.splitlines(keepends=True):
        key, value = setting(line)
        eol = line[len(line.rstrip("\r\n")):] or "\n"
        if key in want:
            seen.add(key)
            if key in BLOCKED and bound(value):
                gone.append("%s = %s" % (key, value))
            line = '%s = "%s"%s' % (key, want[key], eol)
        elif key and pad_hotkey(key) and bound(value):
            gone.append("%s = %s" % (key, value))
            line = '%s = "nul"%s' % (key, eol)
        out.append(line)
    if out and not out[-1].endswith("\n"):
        out[-1] += "\n"
    out += ['%s = "%s"\n' % (k, v) for k, v in want.items() if k not in seen]
    return "".join(out), gone


def problems(text):
    """What must never ship, one line each."""
    values = {}
    for line in text.splitlines():
        key, value = setting(line)
        if key:
            values.setdefault(key, value)   # RetroArch keeps the first line of a key
    hot = {k: v for k, v in values.items() if pad_hotkey(k) and bound(v)}
    guards = {k: v for k, v in hot.items() if k.startswith("input_enable_hotkey_")}
    bad = []
    if values.get(COMBO) == "3" and guards.get(HOTKEY_BUTTON) in COMBO_BUTTONS:
        bad.append("%s 3 with the hotkey button %s, one of its four: the menu does not open"
                   % (COMBO, guards[HOTKEY_BUTTON]))
    if not guards:
        bad += ["%s = %s with no hotkey button: it fires on its own in a game" % kv for kv in hot.items()]
        bad += ["%s is not off for a controller whose autoconfig profile has one: it fires on its own in a game" % key
                for key in BLOCKED if values.get(key, "nul") in ("", "nul")]
    return bad


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__.strip().splitlines()[2].strip())
    path = sys.argv[1]
    with open(path, encoding="utf-8", newline="") as f:
        text = f.read()
    new, gone = set_up(text)
    bad = problems(new)
    if bad:
        sys.exit("%s: %s" % (path, "; ".join(bad)))
    if new != text:
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(new)
    print("retroarch.cfg: the menu is on L1 + R1 + Start + Select; pad hotkeys taken out: %s"
          % (", ".join(gone) or "none"))


if __name__ == "__main__":
    main()
