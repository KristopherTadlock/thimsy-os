#!/usr/bin/env python3
"""Checks the player-slot provisioning files against each other and against
player_slots_plan.md (sections 6.2, 15.0-15.9).

usage: check_player_provisioning.py [REPO_ROOT]   (default: this repo)

Tightened in the padmerge56 review round: this is an exact-value checker,
not a shape checker. It fails on:

- players.txt rows that PadSlots.h parsePlayersLine would reject (the same
  strict grammar, trailing comments included -- never stripped first),
  wrong limits/options, duplicates, or a missing/extra row;
- an unknown profile key, rule key, mode, format or ${variable}, a player rule without
  "always": true, mkdir without a template (or past 3), or a template on
  json_players (Joey64's complete file is the first-run hook's);
- any player rule whose file, values or defaults differ from the exact
  expected table below (descriptor order D1..DN, player counts matching
  players.txt, Dolphin Device/Source/SIDevice, Flycast maple ports,
  ARMSX2 pins, M64 playerMap/profiles/share, Joey64/hakuX slots,
  RetroArch reservations, Yaba D1/D2) -- in particular no hotkey or menu
  key (req 10);
- a RetroArch autoconfig template that is not byte-identical to
  mods/retroarch/Thimsy Player.cfg, or that names the wrong players/alts,
  has Select other than 109, or carries a menu/hotkey key;
- a multitap table (mods/retroarch-multitap/games.json, Q12) whose rows
  disagree with tools/retroarch-multitap/adapters.json variants or its
  own coverage, or that 60-player-slots.sh does not install (players.txt
  likewise: the exact install_system_file lines, not a mention);
- a player rule is exactly the set NanoHotkeys.cpp's playerRule gates on
  Controller Enable (onceIfDefault, ini_section/json_players/json_slots,
  YabaSanshiro 2's player-1 "once", M64Plus FZ's playerMap "once"), so with it stored Off no player rule
  writes or records;
- RetroArch's menu combo L1 + R1 + Start + Select with a hotkey button on
  one of those four, or a pad hotkey of RetroArch's with no hotkey button,
  in what the image makes of retroarch.cfg, or a profile rule that sets
  one of them (CU-ARCD-RA-MENU-3);
- a duplicate JSON key in any file it reads (json.load would keep the
  last silently), or a provision rule that names a slot ("Thimsy
  Player" or a slot descriptor) without being a player rule in the
  expected table -- a set/ini rule cannot smuggle a player binding past
  the exact-value check (the RetroArch autoconfig template excepted,
  checked byte-for-byte above).
"""

import hashlib
import json
import os
import re
import sys

import ra_menu_combo   # beside this file

D = {n: hashlib.sha1((":045e:0b13:uniqueId:thimsy-player-%d" % n).encode()).hexdigest()
     for n in range(1, 17)}
DESCRIPTORS = {v: k for k, v in D.items()}
# Android's virtual keyboard (id -1), which every key Thimsy injects comes from whatever device id it was
# given (InputDispatcher::injectInputEvent). EventHub::createVirtualKeyboardLocked gives it the name
# "Virtual" and the unique id "<virtual>", vendor and product 0; generateDescriptor hashes them so.
# M64Plus FZ's player map drives a player only from a mapped device, so it is player 1's there (R57-JAVA-1).
VIRTUAL_KEYBOARD = hashlib.sha1(b":0000:0000:uniqueId:<virtual>name:Virtual").hexdigest()
EMPTY_PREFS = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n</map>\n"

KNOWN_VARS = {"${sdcard}", "${azahar}", "${flycast}", "${ra_autoconfig}"}
KNOWN_FORMATS = {"ini", "retroarch_cfg", "flycast_mapping", "xml_prefs",
                 "melonds_mapper", "json_keys", "ini_section", "json_players",
                 "json_slots"}
KNOWN_MODES = {"add", "append", "ifUnset", "set", "once", "onceIfDefault"}
RULE_KEYS = {"file", "format", "mode", "values", "defaults", "section",
             "type", "template", "mkdir", "always", "onceFile", "requires",
             "binds", "separator", "assign", "freeKey", "stickClicks",
             "unique", "players", "slots", "onlyDefaults", "while"}
PROFILE_KEYS = {"id", "name", "note", "packages", "actions", "provision",
                "pause",   # the menu's pause of a RetroArch-family app (OA-71)
                # Why there is no "menu" action: the app's own buttons open its menu, or it has none.
                "menu_elsewhere", "no_menu"}

# players.txt, exactly: package -> (limit, standby, menu).
EXPECTED_PLAYERS = {}
for _pkg, _lim in [
        ("com.retroarch.aarch64", 8), ("com.retroarch", 8),
        ("com.retroarch.ra32", 8), ("org.dolphinemu.dolphinemu", 4),
        ("org.dolphinemu.mmjr", 4), ("com.flycast.emulator", 4),
        ("com.armsx2", 8), ("org.mupen64plusae.v3.fzurita", 4),
        ("com.rfandango.haku_x", 4), ("org.devmiyax.yabasanshioro2", 2),
        ("org.ppsspp.ppsspp", 1), ("org.ppsspp.ppssppgold", 1),
        ("org.azahar_emu.azahar", 1), ("me.magnum.melondualds", 1),
        ("com.seedlessds.app", 1), ("org.scummvm.scummvm", 1),
        ("org.vita3k.emulator", 1),
        ("com.shatteredpixel.shatteredpixeldungeon", 1),
        ("runner:libretro", 8)]:
    EXPECTED_PLAYERS[_pkg] = (_lim, 0, False)
EXPECTED_PLAYERS["com.joeysretro.joey64"] = (4, 4, False)
for _pkg in ["org.es_de.frontend", "org.es_de.frontend.galaxy",
             "com.android.launcher3", "com.android.settings",
             # The other home apps: the TV product's three, the second screen's, and Daijisho (GammaOS's
             # frontend before Thimsy). test_padmerge56_fix_r5_native.py checks them against the products.
             "com.example.sampleleanbacklauncher",
             "com.google.android.tvlauncher", "com.android.tv.provision",
             "com.gammaos.secondaryhome", "com.magneticchen.daijishou",
             "com.android.tv.settings", "org.lineageos.lineageparts",
             "org.lineageos.setupwizard", "com.android.systemui", "android",
             "com.android.permissioncontroller",
             "com.google.android.permissioncontroller",
             "com.android.documentsui", "com.android.packageinstaller",
             "org.thimsy.androidgames", "com.gammaos.shadercontrol",
             # Every other non-game app the image ships (X6): the browsers and stores mods/15-update-apps.sh
             # installs, Magisk, the GammaOS control apps base.mk lists, and the LineageOS apps the image keeps
             # (APP-REVIEW.md). Only player 1 navigates them.
             "com.brave.browser", "net.slions.fulguris.full.fdroid",
             "com.aurora.store", "com.topjohnwu.magisk",
             "com.gammaos.joystickled", "com.gammaos.gammaeq",
             "com.gammaos.launchguardcontrol",
             "com.gammaos.secondarydisplaycontrol",
             "com.gammaos.dualstackcontrol", "org.lineageos.glimpse",
             "org.lineageos.eleven", "org.lineageos.etar",
             "org.lineageos.recorder", "com.stevesoltys.seedvault",
             "com.android.calculator2", "org.lineageos.audiofx",
             "com.android.contacts"]:
    EXPECTED_PLAYERS[_pkg] = (1, 0, True)

# Dolphin's sections, exactly (both Config folders carry the same table).
DOLPHIN_SECTIONS = {'GCPad1': {'Buttons/A': '`Button A`',
            'Buttons/B': '`Button X`',
            'Buttons/Start': 'Start',
            'Buttons/X': '`Button B`',
            'Buttons/Y': '`Button Y`',
            'Buttons/Z': '`Button L1`',
            'C-Stick/Down': '`Axis 14+`',
            'C-Stick/Left': '`Axis 11-`',
            'C-Stick/Right': '`Axis 11+`',
            'C-Stick/Up': '`Axis 14-`',
            'D-Pad/Down': '`Axis 16+`',
            'D-Pad/Left': '`Axis 15-`',
            'D-Pad/Right': '`Axis 15+`',
            'D-Pad/Up': '`Axis 16-`',
            'Device': 'Android/1/Thimsy Player 1',
            'Main Stick/Down': '`Axis 1+`',
            'Main Stick/Left': '`Axis 0-`',
            'Main Stick/Right': '`Axis 0+`',
            'Main Stick/Up': '`Axis 1-`',
            'Rumble/Motor': '`Android/0/Device Sensors:Motor 0`',
            'Triggers/L': '`Axis 17+`',
            'Triggers/L-Analog': '`Axis 17+`&`Axis 23+`',
            'Triggers/R': '`Axis 18+`',
            'Triggers/R-Analog': '`Axis 18+`&`Axis 22+`'},
 'GCPad2': {'Buttons/A': '`Button A`',
            'Buttons/B': '`Button X`',
            'Buttons/Start': 'Start',
            'Buttons/X': '`Button B`',
            'Buttons/Y': '`Button Y`',
            'Buttons/Z': '`Button L1`',
            'C-Stick/Down': '`Axis 14+`',
            'C-Stick/Left': '`Axis 11-`',
            'C-Stick/Right': '`Axis 11+`',
            'C-Stick/Up': '`Axis 14-`',
            'D-Pad/Down': '`Axis 16+`',
            'D-Pad/Left': '`Axis 15-`',
            'D-Pad/Right': '`Axis 15+`',
            'D-Pad/Up': '`Axis 16-`',
            'Device': 'Android/2/Thimsy Player 2',
            'Main Stick/Down': '`Axis 1+`',
            'Main Stick/Left': '`Axis 0-`',
            'Main Stick/Right': '`Axis 0+`',
            'Main Stick/Up': '`Axis 1-`',
            'Rumble/Motor': '`Motor 0`',
            'Triggers/L': '`Axis 17+`',
            'Triggers/L-Analog': '`Axis 17+`&`Axis 23+`',
            'Triggers/R': '`Axis 18+`',
            'Triggers/R-Analog': '`Axis 18+`&`Axis 22+`'},
 'GCPad3': {'Buttons/A': '`Button A`',
            'Buttons/B': '`Button X`',
            'Buttons/Start': 'Start',
            'Buttons/X': '`Button B`',
            'Buttons/Y': '`Button Y`',
            'Buttons/Z': '`Button L1`',
            'C-Stick/Down': '`Axis 14+`',
            'C-Stick/Left': '`Axis 11-`',
            'C-Stick/Right': '`Axis 11+`',
            'C-Stick/Up': '`Axis 14-`',
            'D-Pad/Down': '`Axis 16+`',
            'D-Pad/Left': '`Axis 15-`',
            'D-Pad/Right': '`Axis 15+`',
            'D-Pad/Up': '`Axis 16-`',
            'Device': 'Android/3/Thimsy Player 3',
            'Main Stick/Down': '`Axis 1+`',
            'Main Stick/Left': '`Axis 0-`',
            'Main Stick/Right': '`Axis 0+`',
            'Main Stick/Up': '`Axis 1-`',
            'Rumble/Motor': '`Motor 0`',
            'Triggers/L': '`Axis 17+`',
            'Triggers/L-Analog': '`Axis 17+`&`Axis 23+`',
            'Triggers/R': '`Axis 18+`',
            'Triggers/R-Analog': '`Axis 18+`&`Axis 22+`'},
 'GCPad4': {'Buttons/A': '`Button A`',
            'Buttons/B': '`Button X`',
            'Buttons/Start': 'Start',
            'Buttons/X': '`Button B`',
            'Buttons/Y': '`Button Y`',
            'Buttons/Z': '`Button L1`',
            'C-Stick/Down': '`Axis 14+`',
            'C-Stick/Left': '`Axis 11-`',
            'C-Stick/Right': '`Axis 11+`',
            'C-Stick/Up': '`Axis 14-`',
            'D-Pad/Down': '`Axis 16+`',
            'D-Pad/Left': '`Axis 15-`',
            'D-Pad/Right': '`Axis 15+`',
            'D-Pad/Up': '`Axis 16-`',
            'Device': 'Android/4/Thimsy Player 4',
            'Main Stick/Down': '`Axis 1+`',
            'Main Stick/Left': '`Axis 0-`',
            'Main Stick/Right': '`Axis 0+`',
            'Main Stick/Up': '`Axis 1-`',
            'Rumble/Motor': '`Motor 0`',
            'Triggers/L': '`Axis 17+`',
            'Triggers/L-Analog': '`Axis 17+`&`Axis 23+`',
            'Triggers/R': '`Axis 18+`',
            'Triggers/R-Analog': '`Axis 18+`&`Axis 22+`'},
 'Wiimote2': {'Buttons/+': 'Start',
              'Buttons/-': 'Select',
              'Buttons/1': '`Button X`',
              'Buttons/2': '`Button Y`',
              'Buttons/A': '`Button A`',
              'Buttons/B': '`Axis 18+` | `Button B`',
              'Buttons/Home': '@(Select+`Button R3`)',
              'D-Pad/Down': '`Axis 16+`',
              'D-Pad/Left': '`Axis 15-`',
              'D-Pad/Right': '`Axis 15+`',
              'D-Pad/Up': '`Axis 16-`',
              'Device': 'Android/2/Thimsy Player 2',
              'Extension': 'Nunchuk',
              'IR/Auto-Hide': 'False',
              'IR/Dead Zone': '15',
              'IR/Down': '`Axis 14+`',
              'IR/Left': '`Axis 11-`',
              'IR/Recenter': '`Button R3`',
              'IR/Relative Input': 'True',
              'IR/Right': '`Axis 11+`',
              'IR/Up': '`Axis 14-`',
              'Nunchuk/Buttons/C': '`Button L1`',
              'Nunchuk/Buttons/Z': '`Axis 17+`',
              'Nunchuk/Shake/X': '`Button L3`',
              'Nunchuk/Shake/Y': '`Button L3`',
              'Nunchuk/Shake/Z': '`Button L3`',
              'Nunchuk/Stick/Down': '`Axis 1+`',
              'Nunchuk/Stick/Left': '`Axis 0-`',
              'Nunchuk/Stick/Right': '`Axis 0+`',
              'Nunchuk/Stick/Up': '`Axis 1-`',
              'Rumble/Motor': '`Motor 0`',
              'Shake/X': '`Button R1`',
              'Shake/Y': '`Button R1`',
              'Shake/Z': '`Button R1`',
              'Source': '1'},
 'Wiimote3': {'Buttons/+': 'Start',
              'Buttons/-': 'Select',
              'Buttons/1': '`Button X`',
              'Buttons/2': '`Button Y`',
              'Buttons/A': '`Button A`',
              'Buttons/B': '`Axis 18+` | `Button B`',
              'Buttons/Home': '@(Select+`Button R3`)',
              'D-Pad/Down': '`Axis 16+`',
              'D-Pad/Left': '`Axis 15-`',
              'D-Pad/Right': '`Axis 15+`',
              'D-Pad/Up': '`Axis 16-`',
              'Device': 'Android/3/Thimsy Player 3',
              'Extension': 'Nunchuk',
              'IR/Auto-Hide': 'False',
              'IR/Dead Zone': '15',
              'IR/Down': '`Axis 14+`',
              'IR/Left': '`Axis 11-`',
              'IR/Recenter': '`Button R3`',
              'IR/Relative Input': 'True',
              'IR/Right': '`Axis 11+`',
              'IR/Up': '`Axis 14-`',
              'Nunchuk/Buttons/C': '`Button L1`',
              'Nunchuk/Buttons/Z': '`Axis 17+`',
              'Nunchuk/Shake/X': '`Button L3`',
              'Nunchuk/Shake/Y': '`Button L3`',
              'Nunchuk/Shake/Z': '`Button L3`',
              'Nunchuk/Stick/Down': '`Axis 1+`',
              'Nunchuk/Stick/Left': '`Axis 0-`',
              'Nunchuk/Stick/Right': '`Axis 0+`',
              'Nunchuk/Stick/Up': '`Axis 1-`',
              'Rumble/Motor': '`Motor 0`',
              'Shake/X': '`Button R1`',
              'Shake/Y': '`Button R1`',
              'Shake/Z': '`Button R1`',
              'Source': '1'},
 'Wiimote4': {'Buttons/+': 'Start',
              'Buttons/-': 'Select',
              'Buttons/1': '`Button X`',
              'Buttons/2': '`Button Y`',
              'Buttons/A': '`Button A`',
              'Buttons/B': '`Axis 18+` | `Button B`',
              'Buttons/Home': '@(Select+`Button R3`)',
              'D-Pad/Down': '`Axis 16+`',
              'D-Pad/Left': '`Axis 15-`',
              'D-Pad/Right': '`Axis 15+`',
              'D-Pad/Up': '`Axis 16-`',
              'Device': 'Android/4/Thimsy Player 4',
              'Extension': 'Nunchuk',
              'IR/Auto-Hide': 'False',
              'IR/Dead Zone': '15',
              'IR/Down': '`Axis 14+`',
              'IR/Left': '`Axis 11-`',
              'IR/Recenter': '`Button R3`',
              'IR/Relative Input': 'True',
              'IR/Right': '`Axis 11+`',
              'IR/Up': '`Axis 14-`',
              'Nunchuk/Buttons/C': '`Button L1`',
              'Nunchuk/Buttons/Z': '`Axis 17+`',
              'Nunchuk/Shake/X': '`Button L3`',
              'Nunchuk/Shake/Y': '`Button L3`',
              'Nunchuk/Shake/Z': '`Button L3`',
              'Nunchuk/Stick/Down': '`Axis 1+`',
              'Nunchuk/Stick/Left': '`Axis 0-`',
              'Nunchuk/Stick/Right': '`Axis 0+`',
              'Nunchuk/Stick/Up': '`Axis 1-`',
              'Rumble/Motor': '`Motor 0`',
              'Shake/X': '`Button R1`',
              'Shake/Y': '`Button R1`',
              'Shake/Z': '`Button R1`',
              'Source': '1'}}


def fail(msg):
    print("FAIL: " + msg)
    return 1


def load_json_strict(path):
    """json.load that refuses duplicate keys (the last would win silently,
    so a duplicated "values" could hide the rule Nano actually runs)."""
    def hook(pairs):
        out = {}
        for key, value in pairs:
            if key in out:
                raise ValueError("duplicate key %r" % key)
            out[key] = value
        return out
    with open(path) as f:
        return json.load(f, object_pairs_hook=hook)


def parse_players_line(line):
    """PadSlots.h parsePlayersLine, token for token. None: not a row."""
    toks, i = [], 0
    while i < len(line):
        while i < len(line) and line[i] in " \t\r":
            i += 1
        if i >= len(line) or line[i] == "#":
            break
        j = i
        while j < len(line) and line[j] not in " \t\r":
            j += 1
        toks.append(line[i:j])
        i = j
    if len(toks) < 2:
        return None
    name = toks[0]
    if not re.fullmatch(r"[A-Za-z0-9](?:[A-Za-z0-9]|[._-](?=[A-Za-z0-9])|"
                        r":(?=[A-Za-z0-9]))*", name) or name.count(":") > 1:
        return None

    def decimal(t, lo, hi):
        if not re.fullmatch(r"0|[1-9]\d?", t):
            return None
        n = int(t)
        return n if lo <= n <= hi else None

    limit = decimal(toks[1], 1, 16)
    if limit is None:
        return None
    standby, menu, seen = 0, False, set()
    for opt in toks[2:]:
        if opt == "menu" and "menu" not in seen:
            seen.add("menu")
            menu = True
        elif opt.startswith("standby=") and "standby" not in seen:
            seen.add("standby")
            standby = decimal(opt[8:], 1, limit)
            if standby is None:
                return None
        else:
            return None
    if menu and (limit != 1 or "standby" in seen):
        return None
    return name, limit, standby, menu


def check_players_txt(root):
    bad = 0
    seen = {}
    path = os.path.join(root, "mods/gammapad/players.txt")
    with open(path) as f:
        for lineno, line in enumerate(f, 1):
            line = line.rstrip("\n")
            stripped = line.strip()
            if not stripped or stripped.startswith("#"):
                continue
            row = parse_players_line(line)
            if row is None:
                bad += fail("players.txt:%d: %r is not a row PadSlots.h "
                            "accepts" % (lineno, line))
                continue
            pkg, limit, standby, menu = row
            if pkg in seen:
                bad += fail("players.txt:%d: duplicate %s" % (lineno, pkg))
            seen[pkg] = (limit, standby, menu)
    if seen != EXPECTED_PLAYERS:
        for pkg in sorted(set(seen) | set(EXPECTED_PLAYERS)):
            if seen.get(pkg) != EXPECTED_PLAYERS.get(pkg):
                bad += fail("players.txt: %s is %r, expected %r"
                            % (pkg, seen.get(pkg), EXPECTED_PLAYERS.get(pkg)))
    return bad


def shipped_app_packages(root):
    """Non-test packages the image installs that mods/ names: added-apps.txt `package=`, and the
    browsers and store mods/15-update-apps.sh installs."""
    found = set()
    with open(os.path.join(root, "mods/added-apps.txt")) as f:
        for line in f:
            if line.startswith("apk"):
                found.update(re.findall(r"\bpackage=([\w.]+)", line))
    with open(os.path.join(root, "mods/15-update-apps.sh")) as f:
        text = f.read()
    found.update(re.findall(r"^FULGURIS_PKG=([\w.]+)", text, re.M))
    if "com.brave.browser" in text:
        found.add("com.brave.browser")
    if "AuroraStore_" in text:
        found.add("com.aurora.store")
    return found


def check_players_cover_image(root):
    """Every app mods/ installs has a players.txt row (X6): a game by its limit, any other app a
    `menu` row, so an app the checker cannot place never falls to the 16-player default."""
    bad = 0
    for pkg in sorted(shipped_app_packages(root)):
        if pkg not in EXPECTED_PLAYERS:
            bad += fail("players.txt has no row for the shipped package %s" % pkg)
    return bad


def check_descriptors(text, where, also=()):
    bad = 0
    for desc in re.findall(r"\b[0-9a-f]{40}\b", text):
        if desc not in DESCRIPTORS and desc not in also:
            bad += fail("%s: %s is not a slot descriptor" % (where, desc))
    return bad


def expected_player_rules():
    """(profile id, file, format, section) -> (values, defaults) exactly,
    plus the players/slots tables. Values are strings as Nano writes them."""
    exp = []

    def put(pid, file, fmt, section, values, defaults=None):
        exp.append(((pid, file, fmt, section), (values, defaults)))

    arms = "/data/data/com.armsx2/shared_prefs/ARMSX2.xml"
    pins = "{" + ",".join('"%s":%d' % (D[n], n - 1) for n in range(1, 9)) + "}"
    put("armsx2", arms, "xml_prefs", None,
        {"pad_router_pinned": pins}, {"pad_router_pinned": ["", "{}"]})
    put("armsx2", arms, "xml_prefs", None,
        {"pad_router_all_p1": "false"}, {"pad_router_all_p1": []})

    for base in ("${sdcard}/Android/data/org.dolphinemu.dolphinemu/files/Config",
                 "${sdcard}/dolphin-emu/Config"):
        for section, values in DOLPHIN_SECTIONS.items():
            fname = "GCPadNew.ini" if section.startswith("GCPad") else "WiimoteNew.ini"
            put("dolphin", base + "/" + fname, "ini_section", section, values)
        put("dolphin", base + "/Dolphin.ini", "ini", "Core",
            {"SIDevice%d" % i: "6" for i in range(4)},
            {"SIDevice0": [], "SIDevice1": ["0"], "SIDevice2": ["0"],
             "SIDevice3": ["0"]})

    fly_values = {"maple_" + D[n]: (str(n - 1) if n <= 4 else "-1")
                  for n in range(1, 17)}
    fly_values.update({"device%d" % n: "0" for n in (2, 3, 4)})
    # device2..4: Flycast's own default is MDT_None = 10 (core/hw/maple/maple_cfg.h, v2.7 on the image),
    # and a Flycast that has run saves it into emu.cfg, so a present "10" is still the default (PE-7).
    fly_defaults = {k: [] for k in fly_values}
    fly_defaults.update({"device%d" % n: ["10"] for n in (2, 3, 4)})
    put("flycast", "${flycast}/emu.cfg", "ini", "input", fly_values, fly_defaults)

    m64 = ("/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/"
           "org.mupen64plusae.v3.fzurita_preferences.xml")
    m64_map = "1$%s,1$%s,%s" % (D[1], VIRTUAL_KEYBOARD,
                                "".join("%d$%s," % (n, D[n]) for n in range(2, 5)))
    put("mupen64plus-fz", m64, "xml_prefs", None,
        {"playerMap": m64_map,
         "controllerProfile2": "Thimsy", "controllerProfile3": "Thimsy",
         "controllerProfile4": "Thimsy"},
        {"playerMap": [""], "controllerProfile2": [""],
         "controllerProfile3": [""], "controllerProfile4": [""]})
    put("mupen64plus-fz", m64, "xml_prefs", None, {"playerMap": m64_map})   # check_m64_upgrade
    put("mupen64plus-fz", m64, "xml_prefs", None,
        {"inputShareController": "false"}, {"inputShareController": []})

    put("joey64", "/data/data/com.joeysretro.joey64/files/controls/connecting.json",
        "json_keys", None, {"ask": "Never"}, {"ask": ["Every"]})

    ra_values, ra_defaults = {}, {}
    for n in range(1, 9):
        ra_values["input_player%d_reserved_device" % n] = "Thimsy Player %d" % n
        ra_defaults["input_player%d_reserved_device" % n] = [""]
        ra_values["input_player%d_device_reservation_type" % n] = "1"
        ra_defaults["input_player%d_device_reservation_type" % n] = ["0"]
    for n in range(2, 9):
        ra_values["input_player%d_analog_dpad_mode" % n] = "1"
        ra_defaults["input_player%d_analog_dpad_mode" % n] = ["0"]
    ra_values["input_max_users"] = "8"
    ra_defaults["input_max_users"] = ["8", "5"]
    ra_values["android_input_disconnect_workaround"] = "true"
    ra_defaults["android_input_disconnect_workaround"] = ["false"]
    put("retroarch",
        "${sdcard}/Android/data/com.retroarch.aarch64/files/retroarch.cfg",
        "retroarch_cfg", None, ra_values, ra_defaults)

    yaba = ("/data/data/org.devmiyax.yabasanshioro2/shared_prefs/"
            "org.devmiyax.yabasanshioro2_preferences.xml")
    put("yabasanshiro2", yaba, "xml_prefs", None,
        {"pref_player1_inputdevice": D[1]})
    put("yabasanshiro2", yaba, "xml_prefs", None,
        {"pref_player2_inputdevice": D[2]},
        {"pref_player2_inputdevice": ["", "65535"]})   # "65535": Yaba's own "no pad" (PE-5)
    return exp


def check_retroarch_menu_combo(root):
    """RetroArch's menu combo L1 + R1 + Start + Select (3) and a hotkey button on one of those four
    never ship together (the menu would not open), and no pad hotkey ships without a hotkey button
    (it would fire on its own in a game): docs/linux/DECISIONS.md CU-ARCD-RA-MENU-3."""
    bad = 0
    # What the image's step makes of the payload's hotkeys, on the trigger keys and on the axes.
    for state in ("btn", "axis"):
        other = "axis" if state == "btn" else "btn"
        cfg = "".join('%s = "%s"\n' % kv for kv in ra_menu_combo.SHIPPED
                      if not re.fullmatch("input_(save|load)_state_" + other, kv[0]))
        made = ra_menu_combo.set_up(cfg + '%s = "2"\n' % ra_menu_combo.COMBO)[0]
        for says in ra_menu_combo.problems(made):
            bad += fail("scripts/ra_menu_combo.py: %s" % says)
        if '%s = "3"\n' % ra_menu_combo.COMBO not in made:
            bad += fail("scripts/ra_menu_combo.py does not set the menu combo")
    # The image runs it, after the last other step that changes the config's binds.
    with open(os.path.join(root, "mods/10-update-emulators.sh"), encoding="utf-8") as f:
        text = f.read()
    ran = [m.start() for m in re.finditer(
        r'^python3 -I "\$MODS/\.\./scripts/ra_menu_combo\.py" \\\n'
        r'  "\$work/tree/sdcard/Android/data/com\.retroarch\.aarch64/files/retroarch\.cfg"$', text, re.M)]
    binds = [m.start() for m in re.finditer(r"^python3 -I - .*(?:\\\n.*)*files/retroarch\.cfg\"", text, re.M)]
    if len(ran) != 1 or not binds or ran[0] < max(binds):
        bad += fail("mods/10-update-emulators.sh does not run ra_menu_combo.py after its other steps on "
                    "retroarch.cfg (CU-ARCD-RA-MENU-3)")
    # An existing config is one decision, made by Nano (raMenuComboOnce): no rule changes a part of it. No
    # rule may give the slots' autoconfig profile a hotkey either.
    profile = load_json_strict(os.path.join(root, "mods/hotkeys/retroarch.json"))
    for rule in profile.get("provision", []):
        names = list(rule.get("values", {}))
        if rule.get("onceFile"):
            names = [k for k, _v in ra_menu_combo.SHIPPED if k in rule.get("template", "")]
        for key in names:
            if key == ra_menu_combo.COMBO or ra_menu_combo.pad_hotkey(key):
                bad += fail("retroarch.json sets %s; see CU-ARCD-RA-MENU-3" % key)
    return bad


def is_player_rule(pid, rule):
    # The same set NanoHotkeys.cpp's playerRule gates on Controller
    # Enable; keep the two in step. YabaSanshiro 2's player 1 is "once"
    # (overrides the app's arbitrary first-run pick once, then a user
    # re-pick stands -- never "set", which rewrote it every pass), and so
    # is M64Plus FZ's replacement of an earlier build's player map.
    return (rule.get("mode") == "onceIfDefault"
            or rule.get("format") in ("ini_section", "json_players", "json_slots")
            or (pid == "yabasanshiro2" and rule.get("mode") == "once"
                and "pref_player1_inputdevice" in rule.get("values", {}))
            or (pid == "mupen64plus-fz" and rule.get("mode") == "once"
                and "playerMap" in rule.get("values", {})))


def check_m64_upgrade(name, rule):
    """The "once" playerMap rule replaces only the exact map an earlier build wrote (the four slots, no
    virtual keyboard): without that requirement it would overwrite a map the user made."""
    old = "".join("%d$%s," % (n, D[n]) for n in range(1, 5))
    want = {"file": rule.get("file"), "line": '<string name="playerMap">%s</string>' % old}
    if rule.get("requires") != want or rule.get("type") != "string" or "template" in rule or "mkdir" in rule:
        return fail("%s: the once playerMap rule must require exactly the earlier build's map" % name)
    return 0


def check_hotkeys(root):
    bad = 0
    hotkeys = os.path.join(root, "mods/hotkeys")
    expected = expected_player_rules()
    found = {}
    for name in sorted(os.listdir(hotkeys)):
        if not name.endswith(".json"):
            continue
        path = os.path.join(hotkeys, name)
        text = open(path).read()
        bad += check_descriptors(text, name, (VIRTUAL_KEYBOARD,) if name == "mupen64plus-fz.json" else ())
        try:
            profile = load_json_strict(path)
        except Exception as e:
            bad += fail("%s: unreadable JSON: %s" % (name, e))
            continue
        pid = profile.get("id")
        for key in profile:
            if key not in PROFILE_KEYS:
                bad += fail("%s: unknown profile key %r" % (name, key))
        for rule in profile.get("provision", []):
            for key in rule:
                if key not in RULE_KEYS:
                    bad += fail("%s: unknown rule key %r" % (name, key))
            fmt = rule.get("format", "ini")
            mode = rule.get("mode", "add")
            if fmt not in KNOWN_FORMATS:
                bad += fail("%s: unknown format %r" % (name, fmt))
            if mode not in KNOWN_MODES:
                bad += fail("%s: unknown mode %r" % (name, mode))
            for var in re.findall(r"\$\{[^}]*\}", rule.get("file", "")):
                if var not in KNOWN_VARS:
                    bad += fail("%s: unknown path variable %s" % (name, var))
            # Private app data is /data/data/<pkg>/..., never /data/user/0/...: that is a symlink on
            # Android and Nano opens every step with O_NOFOLLOW (PE-1).
            for where in (rule.get("file", ""),
                          (rule.get("requires") or {}).get("file", "")):
                if "/data/user" in where or (where.startswith("/data/") and
                                             not where.startswith("/data/data/")):
                    bad += fail("%s: rule path %r is not under /data/data" % (name, where))
            # Dolphin's GCPadNew.ini is made from a one-line section template (a fresh Dolphin has none
            # until its controller settings are saved) so the four rules can fill it (PE-3).
            if (pid == "dolphin" and fmt == "ini_section"
                    and rule.get("section", "").startswith("GCPad")
                    and rule.get("template") != "[%s]\n" % rule.get("section")):
                bad += fail("%s: %s needs template \"[%s]\\n\" (GCPadNew.ini may not exist yet)"
                            % (name, rule.get("section"), rule.get("section")))
            if "mkdir" in rule:
                if not rule.get("template"):
                    bad += fail("%s: mkdir without template (%s)"
                                % (name, rule.get("file")))
                levels = 1 if rule["mkdir"] is True else rule["mkdir"]
                if not isinstance(levels, int) or not 1 <= levels <= 3:
                    bad += fail("%s: mkdir %r out of bounds" % (name, rule["mkdir"]))
            if not is_player_rule(pid, rule):
                # A rule naming a slot is a player binding wherever it
                # hides (mode/format changed to dodge is_player_rule);
                # only the RetroArch autoconfig template may, and it is
                # checked byte-for-byte in check_retroarch_autoconfig.
                blob = json.dumps(rule)
                autoconfig = (pid == "retroarch" and rule.get("onceFile")
                              and "Thimsy Player" in rule.get("file", ""))
                if not autoconfig and ("Thimsy Player" in blob or
                                       any(d in blob for d in DESCRIPTORS)):
                    bad += fail("%s: rule names a player slot but is not "
                                "a checked player rule (%s)"
                                % (name, rule.get("file")))
                continue
            if pid == "mupen64plus-fz" and rule.get("mode") == "once":
                bad += check_m64_upgrade(name, rule)
            # Player rules: always, exact values/defaults, no hotkey keys.
            if rule.get("always") is not True:
                bad += fail("%s: player rule without always:true (%s)"
                            % (name, rule.get("file")))
            for key in rule.get("values", {}):
                if "hotkey" in key or "menu" in key:
                    bad += fail("%s: player rule writes hotkey/menu key %r"
                                % (name, key))
            if fmt == "json_players":
                if rule.get("template") or "mkdir" in rule:
                    bad += fail("%s: json_players must not create all.json "
                                "(the hook writes the complete file)" % name)
                # The full position map the first-run hook writes, so a
                # player Nano appends is complete in the file itself.
                buttons = {"A": "k96", "B": "k99", "Z": "k104",
                           "Start": "k108", "L": "k102", "R": "k103",
                           "DUp": "k19", "DDown": "k20", "DLeft": "k21",
                           "DRight": "k22", "CUp": "a14-", "CDown": "a14+",
                           "CLeft": "a11-", "CRight": "a11+"}
                want = [{"descriptor": D[n], "name": "Thimsy Player %d" % n,
                         "buttons": buttons, "stick": "LeftStick"}
                        for n in range(1, 5)]
                if rule.get("players") != want:
                    bad += fail("%s: json_players players != D1-D4 full maps in order" % name)
                if rule.get("file") != ("/data/data/com.joeysretro.joey64/"
                                        "files/controls/all.json"):
                    bad += fail("%s: json_players file %r" % (name, rule.get("file")))
                found[("joey64-players",)] = True
                continue
            if fmt == "json_slots":
                want = [{"mode": "device", "key": "u:" + D[n],
                         "name": "Thimsy Player %d" % n} for n in range(1, 5)]
                if rule.get("slots") != want:
                    bad += fail("%s: json_slots slots != D1-D4 in order" % name)
                tmpl = json.loads(rule.get("template") or "{}")
                if tmpl != {"slots": want}:
                    bad += fail("%s: json_slots template != its slots" % name)
                if rule.get("file") != ("/data/data/com.rfandango.haku_x/"
                                        "files/controllers.json"):
                    bad += fail("%s: json_slots file %r" % (name, rule.get("file")))
                found[("hakux-slots",)] = True
                continue
            key = (pid, rule.get("file"), fmt, rule.get("section"))
            if key in found:
                # ARMSX2/M64/Yaba have two rules on one file/format: match by values.
                key = key + (tuple(sorted(rule.get("values", {}))),)
            found[key] = rule
            # Exact match against one expected entry with this identity.
            cands = [(k, v) for k, v in expected
                     if k == (pid, rule.get("file"), fmt, rule.get("section"))]
            values = {k: str(v).lower() if isinstance(v, bool) else str(v)
                      for k, v in rule.get("values", {}).items()}
            if not any(values == v[0] and rule.get("defaults") == v[1]
                       for _k, v in cands):
                bad += fail("%s: player rule %s %s values/defaults differ "
                            "from the expected table: %r / %r"
                            % (name, fmt, rule.get("section"), values,
                               rule.get("defaults")))
            if fmt == "xml_prefs" and rule.get("template") not in (None, EMPTY_PREFS):
                bad += fail("%s: xml_prefs template is not the empty map" % name)
    # Every expected player rule is present (counting the two-rule files).
    counts = {}
    for name in sorted(os.listdir(hotkeys)):
        if not name.endswith(".json"):
            continue
        try:
            profile = load_json_strict(os.path.join(hotkeys, name))
        except Exception:
            continue  # already failed above
        for rule in profile.get("provision", []):
            if is_player_rule(profile.get("id"), rule) and \
                    rule.get("format") not in ("json_players", "json_slots"):
                k = (profile.get("id"), rule.get("file"),
                     rule.get("format", "ini"), rule.get("section"))
                counts[k] = counts.get(k, 0) + 1
    want_counts = {}
    for k, _v in expected:
        want_counts[k] = want_counts.get(k, 0) + 1
    if counts != want_counts:
        bad += fail("player rules present %r, expected %r" % (counts, want_counts))
    for marker in ("joey64-players", "hakux-slots"):
        if (marker,) not in found:
            bad += fail("missing %s rule" % marker)
    return bad


def check_retroarch_autoconfig(root):
    bad = 0
    cfg_path = os.path.join(root, "mods/retroarch/Thimsy Player.cfg")
    cfg = open(cfg_path).read()
    profile = load_json_strict(os.path.join(root, "mods/hotkeys/retroarch.json"))
    templates = [r for r in profile["provision"]
                 if r.get("onceFile") and "Thimsy Player" in r.get("file", "")]
    if len(templates) != 1 or templates[0].get("template") != cfg:
        bad += fail("retroarch.json autoconfig template != Thimsy Player.cfg")
    elif templates[0].get("file") != "${ra_autoconfig}/android/Thimsy Player.cfg":
        bad += fail("retroarch autoconfig file %r" % templates[0].get("file"))
    kv = {}
    for line in cfg.splitlines():
        m = re.match(r'^\s*([A-Za-z0-9_]+)\s*=\s*"?([^"\n]*?)"?\s*$', line)
        if m:
            if m.group(1) in kv:
                bad += fail("Thimsy Player.cfg: duplicate %s" % m.group(1))
            kv[m.group(1)] = m.group(2)
    if kv.get("input_device") != "Thimsy Player 1":
        bad += fail("Thimsy Player.cfg: input_device %r" % kv.get("input_device"))
    for n in range(2, 9):
        i = n - 1
        if kv.get("input_device_alt%d" % i) != "Thimsy Player %d" % n:
            bad += fail("Thimsy Player.cfg: alt%d device %r"
                        % (i, kv.get("input_device_alt%d" % i)))
        if kv.get("input_vendor_id_alt%d" % i) not in ("1118", "0x045e", "045e"):
            bad += fail("Thimsy Player.cfg: alt%d vendor %r"
                        % (i, kv.get("input_vendor_id_alt%d" % i)))
        if kv.get("input_product_id_alt%d" % i) not in ("2835", "0x0b13", "0b13"):
            bad += fail("Thimsy Player.cfg: alt%d product %r"
                        % (i, kv.get("input_product_id_alt%d" % i)))
    for key in kv:
        if re.fullmatch(r"input_\w+_alt(?:[89]|\d\d+)", key):
            bad += fail("Thimsy Player.cfg: alt past _alt7 is never read: %s" % key)
        if "menu" in key or "hotkey" in key:
            bad += fail("Thimsy Player.cfg: menu/hotkey key %s (req 10)" % key)
    if kv.get("input_select_btn") != "109":
        bad += fail("Thimsy Player.cfg: Select must be 109, is %r"
                    % kv.get("input_select_btn"))
    return bad


def check_hook(root):
    hook = os.path.join(root, "mods/joey64-first-run.hook")
    if not os.path.exists(hook):
        return fail("joey64-first-run.hook missing")
    # The controls' writer is the seed both builds share (CU-JOEY64-LINUX-4); the hook asks it for the slot
    # devices' players.
    seed = os.path.join(root, "mods/joey64/seed.sh")
    if not os.path.exists(seed):
        return fail("joey64/seed.sh missing")
    text = open(hook).read()
    bad = 0
    if not re.search(r'^\s*joey64_controls "[^"]+" slots\b', text, re.M):
        bad += fail("joey64-first-run.hook: does not ask joey64_controls for the slots players")
    text += open(seed).read()
    bad += check_descriptors(text, "joey64-first-run.hook")
    order = [DESCRIPTORS[d] for d in re.findall(r"\b[0-9a-f]{40}\b", text)
             if d in DESCRIPTORS]
    if order != [1, 2, 3, 4]:
        bad += fail("joey64-first-run.hook: descriptors %r, expected D1-D4" % order)
    return bad


def check_multitap(root):
    bad = 0
    table_path = os.path.join(root, "mods/retroarch-multitap/games.json")
    adapters_path = os.path.join(root, "tools/retroarch-multitap/adapters.json")
    try:
        table = load_json_strict(table_path)
        adapters_doc = load_json_strict(adapters_path)
        systems = adapters_doc["systems"]
        deny = adapters_doc.get("deny_alternating", {})
        overrides = adapters_doc.get("overrides", {})
    except Exception as e:
        return fail("multitap table/adapters unreadable: %s" % e)
    counts = {}
    seen = set()
    seen_rows = set()
    for row in table.get("games", []):
        counts[row["system"]] = counts.get(row["system"], 0) + 1
        key = (row["core"], row["game"], bool(row["remap"]), bool(row["options"]))
        if key in seen:
            bad += fail("multitap: duplicate file for %r" % (key,))
        seen.add(key)
        row_key = (row["system"], row["core"], row["game"])
        if row_key in seen_rows:
            bad += fail("multitap: duplicate row for %r" % (row_key,))
        seen_rows.add(row_key)
        # RetroArch names per-game files by the content's name without its extension (PROV-3).
        if re.search(r"\.(?:cue|bin|chd|iso|img|m3u)$", row["game"], re.I):
            bad += fail("multitap: %r keeps its file extension: RetroArch never "
                        "reads its per-game file" % row["game"])
        # The Nano writer skips (and now fails on) names it cannot write
        # as a file name; the shipped table must contain none.
        for name in (row["core"], row["game"]):
            if (not name or name in (".", "..") or name.startswith(".")
                    or "/" in name or "\\" in name
                    or any(ord(c) < 0x20 for c in name)):
                bad += fail("multitap: unwritable name %r" % (name,))
        spec = systems.get(row["system"])
        if spec is None or spec["core"] != row["core"] or row["users"] < 3:
            bad += fail("multitap: bad row %r" % (row,))
            continue
        # Multitap off by default per game: a row only for an audited
        # simultaneous title, never a denied one, with the adapter the
        # audit says that game supports (override or system variant).
        base = row["game"].split(" (")[0].strip()
        denied = deny.get(row["system"], []) if isinstance(deny, dict) else deny
        if base in denied:
            bad += fail("multitap: denied title has a row %r" % (row,))
        override = (overrides.get(row["system"]) or {}).get(base)
        if override:
            if (row["remap"] != (override.get("remap") or {})
                    or row["options"] != (override.get("options") or {})):
                bad += fail("multitap: row disagrees with override %r" % (row,))
            continue
        variants = [v for v in spec.get("adapters", [])
                    if v["min_users"] <= row["users"]]
        want = max(variants, key=lambda v: v["min_users"]) if variants else None
        if want is None or row["remap"] != want["remap"] or row["options"] != want["options"]:
            bad += fail("multitap: row disagrees with adapters.json %r" % (row,))
    coverage = table.get("coverage", {})
    if set(coverage) != set(systems):
        bad += fail("multitap: coverage systems %r, adapters %r"
                    % (sorted(coverage), sorted(systems)))
    for system, cov in coverage.items():
        if "excluded" in cov and (cov["rows"] or counts.get(system, 0)):
            bad += fail("multitap: excluded %s has rows" % system)
        if cov["rows"] != counts.get(system, 0):
            bad += fail("multitap: coverage %s says %d rows, table has %d"
                        % (system, cov["rows"], counts.get(system, 0)))
    install = open(os.path.join(root, "mods/60-player-slots.sh")).read()
    for line in ('install_system_file "$MODS/retroarch-multitap/games.json" '
                 '"$dest/retroarch-multitap.json"',
                 'install_system_file "$MODS/gammapad/players.txt" '
                 '"$dest/players.txt"'):
        if line not in install.splitlines():
            bad += fail("60-player-slots.sh does not install: %s" % line)
    return bad


def main(argv):
    root = argv[1] if len(argv) > 1 else os.path.dirname(
        os.path.dirname(os.path.abspath(__file__)))
    bad = check_players_txt(root)
    bad += check_players_cover_image(root)
    bad += check_hotkeys(root)
    bad += check_retroarch_autoconfig(root)
    bad += check_retroarch_menu_combo(root)
    bad += check_hook(root)
    bad += check_multitap(root)
    print("player provisioning: %s" % ("OK" if not bad else "%d failures" % bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
