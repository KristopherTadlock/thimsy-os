#!/usr/bin/env python3
"""Checks the player-slot provisioning files against each other and against
player_slots_plan.md (sections 6.2, 15.0-15.9).

usage: check_player_provisioning.py [REPO_ROOT]   (default: this repo)

- mods/gammapad/players.txt parses: one limit (1-16) per package, options
  only standby=N / menu, no duplicates, Joey64 standby=4, the menu rows.
- Every descriptor in mods/hotkeys/*.json and mods/joey64-first-run.hook is
  a slot descriptor D1-D16 (sha1 of ":045e:0b13:uniqueId:thimsy-player-N").
- The RetroArch autoconfig template in mods/hotkeys/retroarch.json is
  byte-identical to mods/retroarch/Thimsy Player.cfg, names players 1-8
  (main + _alt1.._alt7, each alt with VID/PID), Select is 109, and it has
  no menu or hotkey key (req 10: the stock profile has none).
- No provisioning rule writes a hotkey or menu key (req 10): the keys each
  emulator's player rules may write are listed per profile below.
- onceIfDefault rules carry a defaults entry for every value key.
"""

import hashlib
import json
import os
import re
import sys

DESCRIPTORS = {
    hashlib.sha1((":045e:0b13:uniqueId:thimsy-player-%d" % n).encode())
    .hexdigest(): n
    for n in range(1, 17)
}

# The only keys a player rule may write, per profile (design section 15).
# Anything else in a onceIfDefault / ini_section / json_* rule is a failure:
# in particular no hotkey or menu key (req 10).
ALLOWED = {
    "retroarch": re.compile(
        r"input_player[1-8]_(reserved_device|device_reservation_type|"
        r"analog_dpad_mode)|input_max_users|"
        r"android_input_disconnect_workaround"),
    "flycast": re.compile(r"maple_[0-9a-f]{40}|device[234]"),
    "armsx2": re.compile(r"pad_router_(pinned|all_p1)"),
    "mupen64plus-fz": re.compile(
        r"playerMap|controllerProfile[234]|inputShareController"),
    "joey64": re.compile(r"ask"),
    "hakux": re.compile(r"$^"),          # json_slots: no key/value writes
    "yabasanshiro2": re.compile(r"pref_player[12]_inputdevice"),
    "dolphin": re.compile(
        r"Device|Source|SIDevice[0-3]|Buttons/.*|Main Stick/.*|C-Stick/.*|"
        r"Triggers/.*|D-Pad/.*|IR/.*|Shake/.*|Extension|Nunchuk/.*|"
        r"Rumble/Motor"),
}

PLAYER_MODES = ("onceIfDefault",)
PLAYER_FORMATS = ("ini_section", "json_players", "json_slots")


def fail(msg):
    print("FAIL: " + msg)
    return 1


def check_players_txt(root):
    path = os.path.join(root, "mods/gammapad/players.txt")
    seen = {}
    bad = 0
    with open(path) as f:
        for lineno, line in enumerate(f, 1):
            line = line.split("#")[0].strip()
            if not line:
                continue
            parts = line.split()
            if len(parts) < 2 or not parts[1].isdigit() \
                    or not 1 <= int(parts[1]) <= 16:
                bad += fail("players.txt:%d: %r" % (lineno, line))
                continue
            for opt in parts[2:]:
                if opt != "menu" and not re.fullmatch(r"standby=\d+", opt):
                    bad += fail("players.txt:%d: option %r" % (lineno, opt))
            if parts[0] in seen:
                bad += fail("players.txt:%d: duplicate %s" % (lineno, parts[0]))
            seen[parts[0]] = parts[1:]
    if seen.get("com.joeysretro.joey64") != ["4", "standby=4"]:
        bad += fail("players.txt: Joey64 must be '4 standby=4' (Q9)")
    for pkg in ("org.es_de.frontend", "com.android.settings", "android"):
        if seen.get(pkg) != ["1", "menu"]:
            bad += fail("players.txt: %s must be '1 menu'" % pkg)
    return bad


def check_descriptors(text, where):
    bad = 0
    for desc in re.findall(r"\b[0-9a-f]{40}\b", text):
        if desc not in DESCRIPTORS:
            bad += fail("%s: %s is not a slot descriptor" % (where, desc))
    return bad


def check_hotkeys(root):
    bad = 0
    hotkeys = os.path.join(root, "mods/hotkeys")
    for name in sorted(os.listdir(hotkeys)):
        if not name.endswith(".json"):
            continue
        path = os.path.join(hotkeys, name)
        text = open(path).read()
        bad += check_descriptors(text, name)
        profile = json.loads(text)
        allowed = ALLOWED.get(profile["id"])
        for rule in profile.get("provision", []):
            mode = rule.get("mode")
            fmt = rule.get("format")
            is_player = mode in PLAYER_MODES or fmt in PLAYER_FORMATS \
                or (profile["id"] == "yabasanshiro2" and mode == "set")
            if not is_player:
                continue
            if allowed is None:
                bad += fail("%s: player rule in a profile with none" % name)
                continue
            for key in rule.get("values", {}):
                if not allowed.fullmatch(key):
                    bad += fail("%s: player rule writes %r" % (name, key))
            if mode == "onceIfDefault" and fmt not in PLAYER_FORMATS:
                defaults = rule.get("defaults")
                if defaults is None:
                    bad += fail("%s: onceIfDefault without defaults" % name)
                else:
                    for key in rule.get("values", {}):
                        if key not in defaults:
                            bad += fail("%s: no defaults for %r" % (name, key))
    return bad


def check_retroarch_autoconfig(root):
    bad = 0
    cfg_path = os.path.join(root, "mods/retroarch/Thimsy Player.cfg")
    cfg = open(cfg_path).read()
    profile = json.load(open(os.path.join(root, "mods/hotkeys/retroarch.json")))
    templates = [r["template"] for r in profile["provision"]
                 if r.get("onceFile") and "Thimsy Player" in r.get("file", "")]
    if templates != [cfg]:
        bad += fail("retroarch.json autoconfig template != Thimsy Player.cfg")
    for n in range(1, 9):
        if 'Thimsy Player %d"' % n not in cfg:
            bad += fail("Thimsy Player.cfg: player %d missing" % n)
    for i in range(1, 8):
        for key in ("input_device_alt%d" % i, "input_vendor_id_alt%d" % i,
                    "input_product_id_alt%d" % i):
            if key not in cfg:
                bad += fail("Thimsy Player.cfg: %s missing" % key)
    if re.search(r"^input_\w+_alt(?:[89]|\d\d+) =", cfg, re.M):
        bad += fail("Thimsy Player.cfg: alt past _alt7 is never read")
    if 'input_select_btn = "109"' not in cfg:
        bad += fail("Thimsy Player.cfg: Select must be 109")
    for key in re.findall(r"^(input_\w+) =", cfg, re.M):
        if "menu" in key or "hotkey" in key:
            bad += fail("Thimsy Player.cfg: menu/hotkey key %s (req 10)" % key)
    return bad


def main(argv):
    root = argv[1] if len(argv) > 1 else os.path.dirname(
        os.path.dirname(os.path.abspath(__file__)))
    bad = check_players_txt(root)
    bad += check_hotkeys(root)
    bad += check_retroarch_autoconfig(root)
    hook = os.path.join(root, "mods/joey64-first-run.hook")
    if os.path.exists(hook):
        bad += check_descriptors(open(hook).read(), "joey64-first-run.hook")
    print("player provisioning: %s" % ("OK" if not bad else "%d failures" % bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
