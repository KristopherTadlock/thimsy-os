#!/usr/bin/env python3
"""Thimsy's Wii Remote layouts for Dolphin (wiictl53): the profile files, the per-game table's
history, the unit tests' copy, and the files for a device that has no Nano step yet.

usage: wii_layouts.py --write [NANO_DIR]   writes mods/dolphin-wii/profiles/*.ini from PROFILES below,
                                           adds each new text's hash to games.json "history", and
                                           copies the data to NANO_DIR/test/fixtures/dolphinwii
       wii_layouts.py --check [NANO_DIR]   exits 1 when any of those differs from what --write writes
       wii_layouts.py --apply OUT_DIR CARD [--pad PAD] [--wiimote WIIMOTENEW_INI]
                                           writes the profiles and the 3-letter GameSettings files
                                           for the table's games into OUT_DIR, with manifest.txt
                                           ("<file in OUT_DIR>\\t<device path>"), for Dolphin's folders
                                           moved to the card CARD (its /storage/<CARD> name); PAD is
                                           the pad's Android name (default "Thimsy Player 1", player 1's slot
                                           device; players 2-4 are always "Thimsy Player N").
                                           --wiimote: a copy of the device's WiimoteNew.ini, written
                                           back with Wii Remote 1 filled as Nano's step fills it; one
                                           that binds something is refused before anything is written.
                                           Android only (no Linux image has Dolphin). Copying the files
                                           over replaces those of the same name, the player's too:
                                           Nano's own step, which looks first, is the usual way

The profiles are Dolphin Wii Remote profiles ([Profile], keys as WiimoteNew.ini spells them). The
three bases are written out whole; each game variant is a base with lines changed, removed and
added (the design's sections 1.4 to 1.12). In the repository and on the image the pad's name is
@PAD@ (Nano puts "Thimsy Player 1" there when it writes a profile; the pre-slots name,
persist.gammaos.gamepad.device_name, is only recognised to migrate it).

Hashes ("history") are SHA-256 over the text with @PAD@ in it, LF line ends: Nano's
NanoDolphinWii.cpp normalises a file the same way before it compares, so a profile Thimsy shipped
in any version is recognised and updated, and one the user saved is left alone.

The table (games.json "games") is edited by hand: {"id3", "profile" ("default" = no file, the
Wii Remote 1 default), "others" (only where players 2-4 need another layout than player 1, as
Mario Galaxy's Co-Star: that profile's name; each of them takes its " P2" to " P4" copy),
"sidevice0" (0 unplugs the GameCube pad for that game, else null),
"title", "reason", "actions"}. "actions" (wiibmap53): [{"control", "action", "basis"}], what each
Wii control does in the game for Nano's Button Map: control a key or group the game's profile binds
(as the .ini spells it: "Buttons/A", "Shake", "Nunchuk/Stick", "Swing/Forward"), action 1-3 English
words of at most 24 characters, basis "reason", "known" or "estimate" (Nano leaves estimates out
until they are checked on the Cube). --check also lints them (action_problems) and the profiles
(profile_problems). Apache 2.0, as the repository.
"""

import hashlib
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DATA = os.path.join(ROOT, "mods", "dolphin-wii")
GAMES = os.path.join(DATA, "games.json")
PAD = "@PAD@"
MARKER = "# Thimsy profile v1"
GAME_MARKER = "# Thimsy game settings v1"
FIXTURES = os.path.join("test", "fixtures", "dolphinwii")

RUMBLE = ("Rumble/Motor", "`Android/0/Device Sensors:Motor 0`")
IR_RELATIVE = [("IR/Up", "`Axis 14-`"), ("IR/Down", "`Axis 14+`"), ("IR/Left", "`Axis 11-`"),
               ("IR/Right", "`Axis 11+`"), ("IR/Recenter", "`Button R3`"), ("IR/Dead Zone", "15"),
               ("IR/Relative Input", "True"), ("IR/Auto-Hide", "False")]
# Auto-Hide off: Dolphin hides the pointer 2.5 s after it last moved, and a stick at rest is how a
# relative pointer aims (House of the Dead's crosshair, Silent Hill's flashlight would vanish).
IR_KEYS = [k for k, _ in IR_RELATIVE]

NUNCHUK = [
    ("Device", "Android/1/" + PAD),
    ("Buttons/A", "`Button A`"),
    ("Buttons/B", "`Axis 18+` | `Button B`"),
    ("Buttons/1", "`Button X`"),
    ("Buttons/2", "`Button Y`"),
    ("Buttons/-", "Select"),
    ("Buttons/+", "Start"),
    ("Buttons/Home", "@(Select+`Button R3`)"),
    ("D-Pad/Up", "`Axis 16-`"),
    ("D-Pad/Down", "`Axis 16+`"),
    ("D-Pad/Left", "`Axis 15-`"),
    ("D-Pad/Right", "`Axis 15+`"),
] + IR_RELATIVE + [
    ("Shake/X", "`Button R1`"),
    ("Shake/Y", "`Button R1`"),
    ("Shake/Z", "`Button R1`"),
    ("Extension", "Nunchuk"),
    ("Nunchuk/Buttons/C", "`Button L1`"),
    ("Nunchuk/Buttons/Z", "`Axis 17+`"),
    ("Nunchuk/Stick/Up", "`Axis 1-`"),
    ("Nunchuk/Stick/Down", "`Axis 1+`"),
    ("Nunchuk/Stick/Left", "`Axis 0-`"),
    ("Nunchuk/Stick/Right", "`Axis 0+`"),
    ("Nunchuk/Shake/X", "`Button L3`"),
    ("Nunchuk/Shake/Y", "`Button L3`"),
    ("Nunchuk/Shake/Z", "`Button L3`"),
    RUMBLE,
]

SIDEWAYS = [
    ("Device", "Android/1/" + PAD),
    ("Options/Sideways Wiimote", "True"),
    ("Extension", "None"),
    ("Buttons/1", "`Button A` | `Button X`"),
    ("Buttons/2", "`Button B` | `Button Y`"),
    ("Buttons/A", "`Button L1`"),
    ("Buttons/B", "`Axis 17+`"),
    ("Buttons/-", "Select"),
    ("Buttons/+", "Start"),
    ("Buttons/Home", "@(Select+`Button R3`)"),
    ("D-Pad/Up", "`Axis 16-` | `Axis 1-`"),
    ("D-Pad/Down", "`Axis 16+` | `Axis 1+`"),
    ("D-Pad/Left", "`Axis 15-` | `Axis 0-`"),
    ("D-Pad/Right", "`Axis 15+` | `Axis 0+`"),
] + IR_RELATIVE + [
    ("Shake/X", "`Button R1` | `Axis 18+`"),
    ("Shake/Y", "`Button R1` | `Axis 18+`"),
    ("Shake/Z", "`Button R1` | `Axis 18+`"),
    RUMBLE,
]

CLASSIC = [
    ("Device", "Android/1/" + PAD),
    ("Extension", "Classic"),
    ("Classic/Buttons/A", "`Button B`"),
    ("Classic/Buttons/B", "`Button A`"),
    ("Classic/Buttons/X", "`Button Y`"),
    ("Classic/Buttons/Y", "`Button X`"),
    ("Classic/Buttons/ZL", "`Axis 17+`"),
    ("Classic/Buttons/ZR", "`Axis 18+`"),
    ("Classic/Buttons/-", "Select"),
    ("Classic/Buttons/+", "Start"),
    ("Classic/Buttons/Home", "@(Select+`Button R3`)"),
    ("Classic/Triggers/L", "`Button L1`"),
    ("Classic/Triggers/R", "`Button R1`"),
    ("Classic/Triggers/L-Analog", "`Button L1`"),
    ("Classic/Triggers/R-Analog", "`Button R1`"),
    ("Classic/Left Stick/Up", "`Axis 1-`"),
    ("Classic/Left Stick/Down", "`Axis 1+`"),
    ("Classic/Left Stick/Left", "`Axis 0-`"),
    ("Classic/Left Stick/Right", "`Axis 0+`"),
    ("Classic/Right Stick/Up", "`Axis 14-`"),
    ("Classic/Right Stick/Down", "`Axis 14+`"),
    ("Classic/Right Stick/Left", "`Axis 11-`"),
    ("Classic/Right Stick/Right", "`Axis 11+`"),
    ("Classic/D-Pad/Up", "`Axis 16-`"),
    ("Classic/D-Pad/Down", "`Axis 16+`"),
    ("Classic/D-Pad/Left", "`Axis 15-`"),
    ("Classic/D-Pad/Right", "`Axis 15+`"),
    RUMBLE,
]

SHAKE = ["Shake/X", "Shake/Y", "Shake/Z"]
NSHAKE = ["Nunchuk/Shake/X", "Nunchuk/Shake/Y", "Nunchuk/Shake/Z"]
DPAD = ["D-Pad/Up", "D-Pad/Down", "D-Pad/Left", "D-Pad/Right"]
NUNCHUK_KEYS = [k for k, _ in NUNCHUK if k.startswith("Nunchuk/")]
# What counts as player 2 joining (Thimsy Co-Star): any button or a pushed stick.
JOIN_INPUTS = ["Button A", "Button B", "Button X", "Button Y", "Button L1", "Button R1", "Axis 17+", "Axis 18+",
               "Axis 0-", "Axis 0+", "Axis 1-", "Axis 1+", "Axis 11-", "Axis 11+", "Axis 14-", "Axis 14+",
               "Axis 15-", "Axis 15+", "Axis 16-", "Axis 16+"]
TURNED = "toggle(`Button L3`)"   # Thimsy Party: the remote held sideways


def variant(base, remove=(), change=(), add=()):
    """base with the keys in remove dropped, those in change given a new value in place, and add's
    lines after the rest (before Rumble/Motor, which stays last)."""
    change = dict(change)
    unknown = set(remove) - {k for k, _ in base}   # a misspelled one would stay bound, unseen
    assert not unknown, "removed keys the base lacks: %s" % sorted(unknown)
    out = [(k, change.pop(k, v)) for k, v in base if k not in remove]
    assert not change, "changed keys the base lacks: %s" % sorted(change)
    rumble = [kv for kv in out if kv[0] == "Rumble/Motor"]
    out = [kv for kv in out if kv[0] != "Rumble/Motor"]
    keys = {k for k, _ in out}
    for k, v in add:
        assert k not in keys, "added twice: " + k
        out.append((k, v))
        keys.add(k)
    return out + rumble


def three(keys, value):
    return [(k, value) for k in keys]


# name -> (file stem, lines, short description for the docs)
PROFILES = {
    "Thimsy Nunchuk": ("nunchuk", NUNCHUK, "Wii Remote and Nunchuk (the default for Wii games)"),
    "Thimsy Sideways": ("sideways", SIDEWAYS, "Wii Remote held sideways"),
    "Thimsy Classic": ("classic", CLASSIC, "Classic Controller"),
    "Thimsy NSMB Wii": ("nsmb_wii", variant(SIDEWAYS, remove=IR_KEYS,
                                            add=[("Tilt/Left", "`Axis 11-`"), ("Tilt/Right", "`Axis 11+`")]),
                        "New Super Mario Bros. Wii: sideways, tilt on the right stick"),
    "Thimsy Mario Galaxy": ("mario_galaxy", variant(NUNCHUK, remove=NSHAKE, add=[
        # One toggle family for the mode: the orientation setting as an expression (Dolphin's
        # settings take one) rather than the Upright Toggle hotkey, whose state is kept apart from
        # the toggle() copies and could fall out of step with them when the input config reloads.
        ("Options/Upright Wiimote", "toggle(`Button L3`)"),
        ("Tilt/Forward", "`Axis 1-` & toggle(`Button L3`)"),
        ("Tilt/Backward", "`Axis 1+` & toggle(`Button L3`)"),
        ("Tilt/Left", "`Axis 0-` & toggle(`Button L3`)"),
        ("Tilt/Right", "`Axis 0+` & toggle(`Button L3`)")]),
        "Super Mario Galaxy 1 and 2: L3 turns upright tilt on and off"),
    "Thimsy Twilight Princess": ("twilight_princess", variant(NUNCHUK, change=[
        ("Buttons/B", "`Axis 18+`")] + three(SHAKE, "`Button B`") + three(NSHAKE, "`Button R1` | `Button L3`")),
        "Twilight Princess: sword on the right face button, spin on R1"),
    "Thimsy Skyward Sword": ("skyward_sword", variant(NUNCHUK, remove=SHAKE + IR_KEYS, change=[
        ("Buttons/B", "`Axis 18+`")], add=[
        ("Swing/Up", "`Axis 14-` & !(`Button R1` | toggle(`Button B`))"),
        ("Swing/Down", "`Axis 14+` & !(`Button R1` | toggle(`Button B`))"),
        ("Swing/Left", "`Axis 11-` & !(`Button R1` | toggle(`Button B`))"),
        ("Swing/Right", "`Axis 11+` & !(`Button R1` | toggle(`Button B`))"),
        ("Swing/Forward", "`Button R3`"),
        ("IR/Up", "`Axis 14-` & `Button R1`"),
        ("IR/Down", "`Axis 14+` & `Button R1`"),
        ("IR/Left", "`Axis 11-` & `Button R1`"),
        ("IR/Right", "`Axis 11+` & `Button R1`"),
        ("IR/Dead Zone", "15"),
        ("IR/Relative Input", "False"),
        ("IR/Auto-Hide", "False"),
        ("Tilt/Forward", "`Axis 14-` & toggle(`Button B`) & !`Button R1`"),
        ("Tilt/Backward", "`Axis 14+` & toggle(`Button B`) & !`Button R1`"),
        ("Tilt/Left", "`Axis 11-` & toggle(`Button B`) & !`Button R1`"),
        ("Tilt/Right", "`Axis 11+` & toggle(`Button B`) & !`Button R1`")]),
        "Skyward Sword (experimental): right stick swings, R1 aims, right face button tilts"),
    # The D-pad's Down is the game's missile (held: the seeker's targets), so it gets the right face
    # button and the jump stays on R1; the game leaves the other three directions alone (NOT_BOUND).
    "Thimsy Metroid Prime 3": ("metroid_prime_3", variant(NUNCHUK, remove=DPAD + NSHAKE, change=[
        ("Buttons/A", "`Button A` | `Axis 18+`"),
        ("Buttons/B", "`Button R1`"),
        ("IR/Relative Input", "False"),
        ("IR/Auto-Hide", "False"),
        ("IR/Dead Zone", "10")] + three(SHAKE, "`Button R3`"), add=[
        ("D-Pad/Down", "`Button B`"),
        ("Swing/Forward", "`Axis 16-` & !`Axis 17+`"),
        ("Swing/Backward", "`Axis 16+`"),
        ("Tilt/Left", "`Axis 15-`"),
        ("Tilt/Right", "`Axis 15+`"),
        ("Tilt/Angle", "90"),
        ("Nunchuk/Swing/Forward", "`Axis 16-` & `Axis 17+`"),
        ("Nunchuk/Swing/Backward", "`Button L3`")]),
        "Metroid Prime 3: the right stick aims and springs back, missiles on the right face button, gestures on the D-pad"),
    "Thimsy Metroid Other M": ("metroid_other_m", variant(SIDEWAYS, remove=SHAKE, change=[
        ("Buttons/1", "`Button A` | `Button X`"),
        ("Buttons/2", "`Button B`"),
        ("Buttons/A", "`Axis 18+` | `Button Y`"),
        ("Buttons/B", "`Button L1` | `Button R1`"),
        ("IR/Auto-Hide", "False")], add=[
        # Holding Y cancels sideways as well (Dolphin XORs each hold with its setting, so upright
        # on a sideways remote would point it left): the remote upright, for Concentration.
        ("Hotkeys/Sideways Hold", "`Axis 17+` | `Button Y`"),
        ("Hotkeys/Upright Hold", "`Button Y`"),
        ("IR/Hide", "!`Axis 17+`")]),
        "Metroid: Other M: hold L2 for first person"),
    # Sideways, but the game also has the remote pointed at the screen (Tippi, needed to go on), which
    # a remote held sideways never is: R2 held points it, and the pointer is hidden otherwise, as the
    # game stops for Tippi for as long as it sees one.
    "Thimsy Super Paper Mario": ("super_paper_mario", variant(SIDEWAYS, change=three(SHAKE, "`Button R1`"), add=[
        ("Hotkeys/Sideways Hold", "`Axis 18+`"),
        ("IR/Hide", "!`Axis 18+`")]),
        "Super Paper Mario: sideways, hold R2 to point with the right stick"),
    "Thimsy Gestures": ("gestures", variant(NUNCHUK, remove=["IR/Recenter"], change=[
        ("Buttons/B", "`Axis 18+`"),
        ("IR/Up", "`Axis 14-` & `Button L1`"),
        ("IR/Down", "`Axis 14+` & `Button L1`"),
        ("IR/Left", "`Axis 11-` & `Button L1`"),
        ("IR/Right", "`Axis 11+` & `Button L1`"),
        ("IR/Relative Input", "False"),
        ("IR/Auto-Hide", "True")] + three(SHAKE, "`Button B`") + three(NSHAKE, "`Button B`"), add=[
        ("Swing/Up", "`Axis 14-` & !`Button L1`"),
        ("Swing/Down", "(`Axis 14+` & !`Button L1`) | `Button R1`"),
        ("Swing/Left", "`Axis 11-` & !`Button L1`"),
        ("Swing/Right", "`Axis 11+` & !`Button L1`"),
        ("Swing/Forward", "`Button R3`"),
        ("Nunchuk/Swing/Forward", "`Button L3`"),
        ("Nunchuk/Swing/Down", "`Button R1`")]),
        "Gesture games (The Force Unleashed 1 and 2, Spider-Man): swings on the right stick"),
    "Thimsy Nunchuk Plus": ("nunchuk_plus", variant(NUNCHUK, change=[
        ("Buttons/B", "`Axis 18+`")] + three(NSHAKE, "`Button R1` | `Button L3`"), add=[
        ("Swing/Down", "`Button B`"),
        ("Nunchuk/Swing/Down", "`Button B`")]),
        "Tomb Raider: Underworld, Silent Hill: R1 shakes both, the right face button pulls"),
    "Thimsy Sluggers": ("sluggers", variant(NUNCHUK, remove=IR_KEYS, change=[
        ("Buttons/B", "`Button B`")] + three(SHAKE, "`Axis 18+`"), add=[
        ("Swing/Forward", "`Axis 18+`"),
        ("Swing/Backward", "`Button R1`"),
        ("Tilt/Forward", "`Axis 14-`"),
        ("Tilt/Backward", "`Axis 14+`"),
        ("Tilt/Left", "`Axis 11-`"),
        ("Tilt/Right", "`Axis 11+`")]),
        "Mario Super Sluggers: swing on R2, charge on R1, curve on the right stick"),
    # ---- multiplayer (2026-12-23) ----
    "Thimsy Co-Star": ("co_star", variant(NUNCHUK, remove=NUNCHUK_KEYS, change=[
        ("Extension", "None"),
        ("IR/Up", "`Axis 14-` | `Axis 1-`"),
        ("IR/Down", "`Axis 14+` | `Axis 1+`"),
        ("IR/Left", "`Axis 11-` | `Axis 0-`"),
        ("IR/Right", "`Axis 11+` | `Axis 0+`")], add=[
        # Dolphin keeps all four remotes connected, so an idle player 2's star would sit in the middle
        # of the picture. $joined stays 1 from the first press or push (0.5: past a worn stick's rest).
        # Not Auto-Hide: that takes the star away after 2.5 s, while A holds an enemy still.
        ("IR/Hide", "!($joined = $joined | (" + " | ".join("`%s`" % i for i in JOIN_INPUTS) + ") > 0.5)")]),
        "Super Mario Galaxy 1 and 2, players 2-4: the pointer on either stick, hidden until they join"),
    "Thimsy Party": ("party", [
        ("Device", "Android/1/" + PAD),
        ("Options/Sideways Wiimote", TURNED),
        ("Extension", "None"),
        ("Buttons/A", "`Button L1` | (`Button A` & !%s)" % TURNED),
        ("Buttons/B", "`Axis 17+` | (`Button B` & !%s)" % TURNED),
        ("Buttons/1", "`Button X` | (`Button A` & %s)" % TURNED),
        ("Buttons/2", "`Button Y` | (`Button B` & %s)" % TURNED),
        ("Buttons/-", "Select"),
        ("Buttons/+", "Start"),
        ("Buttons/Home", "@(Select+`Button R3`)"),
        ("D-Pad/Up", "`Axis 16-` | (`Axis 1-` & %s)" % TURNED),
        ("D-Pad/Down", "`Axis 16+` | (`Axis 1+` & %s)" % TURNED),
        ("D-Pad/Left", "`Axis 15-` | (`Axis 0-` & %s)" % TURNED),
        ("D-Pad/Right", "`Axis 15+` | (`Axis 0+` & %s)" % TURNED),
        ("IR/Up", "`Axis 14-` & !`Axis 18+`"),
        ("IR/Down", "`Axis 14+` & !`Axis 18+`"),
        ("IR/Left", "`Axis 11-` & !`Axis 18+`"),
        ("IR/Right", "`Axis 11+` & !`Axis 18+`"),
        ("IR/Recenter", "`Button R3` & !`Axis 18+`"),
        ("IR/Dead Zone", "15"),
        ("IR/Relative Input", "True"),
        ("IR/Auto-Hide", "False"),
        ("Tilt/Forward", "`Axis 1-`"),
        ("Tilt/Backward", "`Axis 1+`"),
        ("Tilt/Left", "`Axis 0-`"),
        ("Tilt/Right", "`Axis 0+`"),
        ("Swing/Up", "`Axis 14-` & `Axis 18+`"),
        ("Swing/Down", "`Axis 14+` & `Axis 18+`"),
        ("Swing/Left", "`Axis 11-` & `Axis 18+`"),
        ("Swing/Right", "`Axis 11+` & `Axis 18+`"),
        ("Swing/Forward", "`Button R3` & `Axis 18+`"),
        ("Shake/X", "`Button R1`"),
        ("Shake/Y", "`Button R1`"),
        ("Shake/Z", "`Button R1`"),
        RUMBLE],
        "Mario Party 8 and 9, Wii Party: L3 turns the remote sideways and back, R2 and the right stick swing"),
    "Thimsy Racer": ("racer", variant(SIDEWAYS, change=[
        ("Buttons/1", "`Button A` | `Axis 17+`"),
        ("Buttons/2", "`Button B` | `Axis 18+`"),
        ("Buttons/A", "`Button L1` | `Button X`"),
        ("Buttons/B", "`Button Y`"),
        ("D-Pad/Up", "`Axis 16-`"),
        ("D-Pad/Down", "`Axis 16+`"),
        ("D-Pad/Left", "`Axis 15-`"),
        ("D-Pad/Right", "`Axis 15+`")] + three(SHAKE, "`Button R1`"), add=[
        ("Tilt/Forward", "`Axis 1-`"),
        ("Tilt/Backward", "`Axis 1+`"),
        ("Tilt/Left", "`Axis 0-`"),
        ("Tilt/Right", "`Axis 0+`"),
        ("Tilt/Angle", "60")]),
        "Tilt racers (Excitebots, Tony Hawk's Downhill Jam): steer with the left stick, gas on R2"),
    "Thimsy Nunchuk Tilt": ("nunchuk_tilt", variant(NUNCHUK, change=[
        ("Buttons/B", "`Axis 18+`"),
        ("Nunchuk/Buttons/C", "`Button B`")], add=[
        # A quarter turn about the pointing axis: the aim stays where it is.
        ("Tilt/Right", "`Button L1`"),
        ("Tilt/Angle", "90")]),
        "Dead Space: Extraction: L1 held twists the remote (alternate fire), the right stick still aims"),
    "Thimsy Classic No Pointer": ("classic_no_pointer", variant(CLASSIC, add=[("IR/Hide", "+1")]),
        "Dragon Ball Z: Budokai Tenkaichi: Classic Controller with the remote's pointer hidden"),
}
RACER = PROFILES["Thimsy Racer"][1]
PROFILES["Thimsy Excite Truck"] = ("excite_truck", variant(RACER, change=[
    # The turbo is the remote's D-pad alone, and the left thumb is steering: L1 presses its Up.
    ("Buttons/A", "`Button X`"),
    ("D-Pad/Up", "`Axis 16-` | `Button L1`")]),
    "Excite Truck: as Thimsy Racer, turbo on L1")
DRAG = "toggle(`Button L3`)"   # ProStreet's drag races: the remote pointed at the screen, not sideways
PROFILES["Thimsy ProStreet"] = ("prostreet", variant(RACER, change=[
    ("Options/Sideways Wiimote", "!" + DRAG),
    ("Buttons/B", "`Button Y` | (`Axis 18+` & %s)" % DRAG),
    ("IR/Up", "`Axis 14-` & !" + DRAG),
    ("IR/Down", "`Axis 14+` & !" + DRAG)], add=[
    ("Swing/Up", "`Axis 14-` & " + DRAG),
    ("Swing/Down", "`Axis 14+` & " + DRAG)]),
    "Need for Speed ProStreet: as Thimsy Racer; L3 for drag races: gas on R2, the right stick shifts")
# The jump and the missile the other way round than in Thimsy Metroid Prime 3.
PROFILES["Thimsy Prime Trilogy"] = ("prime_trilogy", variant(PROFILES["Thimsy Metroid Prime 3"][1], remove=["D-Pad/Down"],
    change=[("Buttons/B", "`Button B`")], add=[("D-Pad/Down", "`Button R1`")]),
    "Metroid Prime Trilogy: as Metroid Prime 3, missiles on R1")


def profile_text(name):
    lines = PROFILES[name][1]
    return MARKER + "\n[Profile]\n" + "".join("%s = %s\n" % kv for kv in lines)


def profile_text_for(name, player):
    """Player N's copy (padmerge56 section 15.3), as NanoDolphinWii::profileTextFor writes it:
    bound to Android/<N>/Thimsy Player <N>, rumble the slot's own unqualified `Motor 0`."""
    text = profile_text(name)
    if player <= 1:
        return text
    text = text.replace("Android/1/" + PAD,
                        "Android/%d/Thimsy Player %d" % (player, player))
    return text.replace("`Android/0/Device Sensors:Motor 0`", "`Motor 0`")


def player_profile(game, player):
    """The profile player N's Wii Remote takes in a game: "others" for 2-4 where it has one."""
    if player <= 1:
        return game["profile"]
    return "%s P%d" % (game.get("others") or game["profile"], player)


def game_text(game):
    # All four remotes named (the section 15.3 invariant), Classic games unplug all four
    # GameCube pads.
    text = GAME_MARKER + "\n[Controls]\n"
    for n in range(1, 5):
        text += "WiimoteProfile%d = %s\n" % (n, player_profile(game, n))
    if game.get("sidevice0") is not None:
        text += "[Core]\n" + "".join(
            "SIDevice%d = %d\n" % (n, game["sidevice0"]) for n in range(4))
    return text


def sha(text):
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def load_games():
    with open(GAMES, encoding="utf-8") as f:
        return json.load(f)


def files_of(games):
    """{name in history: text}: the profiles ("Thimsy Nunchuk.ini") and the games' files
    ("GameSettings/RMC.ini")."""
    out = {}
    for name in PROFILES:
        for player in range(1, 5):
            suffix = "" if player == 1 else " P%d" % player
            out[name + suffix + ".ini"] = profile_text_for(name, player)
    for g in games["games"]:
        if g["profile"] != "default":
            out["GameSettings/%s.ini" % g["id3"]] = game_text(g)
    return out


# The games whose shipped layout plays on the Wii Remote's (or the Classic Controller's) D-pad: on a device
# with no left stick their built-in D-pad stays a D-pad, not the left stick the Wii platform defaults to
# (docs/linux/DECISIONS.md CU-DPAD-AXIS-13). games.json carries it as "dpad": "dpad".
DPAD_GAMES = (
    # The D-pad moves or chooses, and nothing else is on a stick.
    "SF8", "SUK", "RPB", "RB6", "WM8", "ST7", "RK5", "RMK", "S2L", "R7P", "SIL",
    "SMN", "R8P", "R3O",                    # held sideways
    "RSS", "RNC", "RJZ", "SVM", "RKF",      # Classic Controller, only the D-pad moves
    "RGS", "SBD",                           # Nunchuk layout, no stick action
    # To be confirmed by the owner: party games with tilt minigames, and Classic games where D-pad and
    # stick do the same.
    "RM8", "SSQ", "SUP", "RG2", "R3N", "SOJ", "RF7", "RKM", "RFE",
)


def with_dpad(game):
    """The game's entry with "dpad" as DPAD_GAMES has it, after "profile"."""
    out = {}
    for k, v in game.items():
        if k == "dpad":
            continue
        out[k] = v
        if k == "profile" and game["id3"] in DPAD_GAMES:
            out["dpad"] = "dpad"
    return out


def updated_games(games):
    """games.json with "profiles" from PROFILES and every current text's hash in "history" (a new
    text gets the next version of its name; earlier versions stay, so Nano still recognises them)."""
    g = dict(games)
    g["games"] = [with_dpad(game) for game in games["games"]]
    g["profiles"] = [{"name": n, "file": "profiles/%s.ini" % PROFILES[n][0], "about": PROFILES[n][2]}
                     for n in PROFILES]
    history = list(games.get("history", []))
    for name, text in sorted(files_of(games).items()):
        h = sha(text)
        mine = [e for e in history if e["name"] == name]
        if any(e["sha256"] == h for e in mine):
            continue
        history.append({"name": name, "version": max([e["version"] for e in mine] or [0]) + 1, "sha256": h})
    g["history"] = sorted(history, key=lambda e: (e["name"], e["version"]))
    return g


def dumps(obj):
    return json.dumps(obj, indent=1, ensure_ascii=False) + "\n"


def wanted(nano_dir):
    """{path: text} of everything --write writes."""
    games = updated_games(load_games())
    out = {GAMES: dumps(games)}
    for name, (stem, _, _) in PROFILES.items():
        out[os.path.join(DATA, "profiles", stem + ".ini")] = profile_text(name)
    if nano_dir:
        fx = os.path.join(nano_dir, FIXTURES)
        out[os.path.join(fx, "games.json")] = dumps(games)
        for name, (stem, _, _) in PROFILES.items():
            out[os.path.join(fx, "profiles", stem + ".ini")] = profile_text(name)
    return out


# Profile keys that are settings, not inputs: an action can't name them.
SETTING_KEYS = ("Device", "Extension", "IR/Dead Zone", "IR/Relative Input", "IR/Auto-Hide",
                "Tilt/Angle", "Rumble/Motor")
BASES = ("reason", "known", "estimate")


def bound_controls(profile_name):
    """The input keys a profile binds (non-empty, settings and constants left out; the two orientation
    options count only as an expression, the Mario Galaxy and Party toggles)."""
    keys = set()
    for k, v in PROFILES[profile_name][1]:
        if not v.strip() or k in SETTING_KEYS:
            continue
        if k in ("Options/Upright Wiimote", "Options/Sideways Wiimote") and v.strip().lower() in ("true", "false"):
            continue
        if v.strip().lstrip("+-").isdigit():   # always on or off (Thimsy Classic No Pointer's IR/Hide)
            continue
        keys.add(k)
    return keys


def action_problems(games):
    """What is wrong with the games' "actions": a control the game's profile does not bind (a key, or a
    group with a bound key under it), an action that is not 1-3 words of at most 24 characters, a
    control named twice, a basis not one of BASES."""
    problems = []
    for g in games["games"]:
        acts = g.get("actions", [])
        if not isinstance(acts, list):
            problems.append("%s: actions is not a list" % g["id3"])
            continue
        prof = "Thimsy Nunchuk" if g["profile"] == "default" else g["profile"]
        keys = bound_controls(prof) if prof in PROFILES else set()
        seen = set()
        for a in acts:
            c, text, basis = a.get("control", ""), a.get("action", ""), a.get("basis", "")
            where = "%s %s" % (g["id3"], c)
            if c in seen:
                problems.append(where + ": named twice")
            seen.add(c)
            if c not in keys and not any(k.startswith(c + "/") for k in keys):
                problems.append(where + ": not bound by " + prof)
            # A remote held sideways points away from the screen: a game that is pointed at needs a hold.
            if c == "IR" and ("Options/Sideways Wiimote", "True") in PROFILES[prof][1] and "Hotkeys/Sideways Hold" not in keys:
                problems.append(where + ": never on the screen, %s holds the remote sideways" % prof)
            if not text or len(text) > 24 or len(text.split()) > 3 or text != " ".join(text.split()):
                problems.append(where + ": action must be 1-3 words, at most 24 characters")
            if basis not in BASES:
                problems.append(where + ": basis must be one of " + ", ".join(BASES))
    return problems


# The buttons and directions of each controller. A profile binds all of its controller's, or a game
# asks for one the player does not have. NOT_BOUND: those a game does not use.
WIIMOTE_CONTROLS = ["Buttons/" + b for b in ("A", "B", "1", "2", "-", "+", "Home")] + DPAD
CONTROLS = {
    "None": WIIMOTE_CONTROLS,
    "Nunchuk": WIIMOTE_CONTROLS + ["Nunchuk/Buttons/C", "Nunchuk/Buttons/Z"]
               + ["Nunchuk/Stick/" + d for d in ("Up", "Down", "Left", "Right")],
    "Classic": ["Classic/Buttons/" + b for b in ("A", "B", "X", "Y", "ZL", "ZR", "-", "+", "Home")]
               + ["Classic/Triggers/" + t for t in ("L", "R")]
               + ["Classic/%s/%s" % (g, d) for g in ("Left Stick", "Right Stick", "D-Pad")
                  for d in ("Up", "Down", "Left", "Right")],
}
NOT_BOUND = {n: ("D-Pad/Up", "D-Pad/Left", "D-Pad/Right") for n in ("Thimsy Metroid Prime 3", "Thimsy Prime Trilogy")}
SWITCHES = ("Options/Sideways Wiimote", "IR/Relative Input", "IR/Auto-Hide")   # True or False
TURNABLE = "Options/Sideways Wiimote"   # or a button that turns the remote (Thimsy Party's L3)
NUMBERS = ("IR/Dead Zone", "Tilt/Angle")
# The way each direction points on the pad: the stick and hat axes across (0, 11, 15) and along (1,
# 14, 16), minus being left and up. The triggers (17, 18) point nowhere.
ACROSS, ALONG = ("0", "11", "15"), ("1", "14", "16")
DIRECTIONS = {"Up": (ALONG, "-"), "Down": (ALONG, "+"), "Forward": (ALONG, "-"), "Backward": (ALONG, "+"),
              "Left": (ACROSS, "-"), "Right": (ACROSS, "+")}


def profile_problems(profiles):
    """What a player would find dead or the wrong way round in the profiles ({name: lines}): a value
    of the wrong kind (Dolphin reads "Buttons/A = True" as no button), binds on an extension that is
    not plugged in, a control of the controller with no bind, a direction on the wrong axis."""
    problems = []
    for name, lines in profiles.items():
        keys = dict(lines)
        ext = keys.get("Extension")
        if ext not in CONTROLS:
            problems.append("%s: Extension = %s" % (name, ext))
            continue
        for k in CONTROLS[ext]:
            if not keys.get(k) and k not in NOT_BOUND.get(name, ()):
                problems.append("%s: %s is not bound" % (name, k))
        for k, v in lines:
            where = "%s: %s = %s" % (name, k, v)
            if k in ("Device", "Extension", "Rumble/Motor"):
                continue
            if k in SWITCHES or k in NUMBERS:
                if k == TURNABLE and "`" in v:
                    continue
                if not (v in ("True", "False") if k in SWITCHES else re.fullmatch(r"\d+", v)):
                    problems.append(where + ": not a value of this setting")
                continue
            # +1 hides the pointer for good (Thimsy Classic No Pointer).
            if "`" not in v and v not in ("Select", "Start") and (k, v) != ("IR/Hide", "+1"):
                problems.append(where + ": names no button")
            if k.split("/")[0] in ("Nunchuk", "Classic") and k.split("/")[0] != ext:
                problems.append(where + ": the extension is " + ext)
            axes, sign = DIRECTIONS.get(k.split("/")[-1], (None, None))
            for axis, s in re.findall(r"`Axis (\d+)([-+])`", v) if axes else ():
                if axis not in ("17", "18") and (axis not in axes or s != sign):
                    problems.append(where + ": points another way")
    return problems


def check(want):
    stale = []
    for path, text in want.items():
        try:
            with open(path, encoding="utf-8", newline="") as f:
                if f.read() == text:
                    continue
        except OSError:
            pass
        stale.append(path)
    return stale


def write(want):
    for path, text in want.items():
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)


IMU_DEFAULT = {
    "IMUAccelerometer/Up": "Accel Up", "IMUAccelerometer/Down": "Accel Down", "IMUAccelerometer/Left": "Accel Left",
    "IMUAccelerometer/Right": "Accel Right", "IMUAccelerometer/Forward": "Accel Forward",
    "IMUAccelerometer/Backward": "Accel Backward", "IMUGyroscope/Pitch Up": "Gyro Pitch Up",
    "IMUGyroscope/Pitch Down": "Gyro Pitch Down", "IMUGyroscope/Roll Left": "Gyro Roll Left",
    "IMUGyroscope/Roll Right": "Gyro Roll Right", "IMUGyroscope/Yaw Left": "Gyro Yaw Left",
    "IMUGyroscope/Yaw Right": "Gyro Yaw Right"}
BIND_PREFIXES = ("Buttons/", "D-Pad/", "IR/", "Shake/", "Swing/", "Tilt/", "Nunchuk/", "Classic/", "Hotkeys/")


def fill_wiimote1(text, pad="Thimsy Player 1"):
    """WiimoteNew.ini with Wii Remote 1 given the Thimsy Nunchuk layout, as NanoDolphinWii.cpp
    fillWiimote1 does: only when it binds nothing; the pad's name and rumble lines kept, the
    extension made the Nunchuk in its place, the orientation options dropped; the motion-sensor
    lines dropped where they are Dolphin's default text. None when it binds something, or when a file
    edited by hand has the section twice. A byte order mark and letter case are read past, as Dolphin
    and Nano do: a bind behind them is the player's too."""
    text = text.removeprefix("\ufeff")
    eol = "\r\n" if "\r\n" in text.split("\n", 1)[0] + "\n" else "\n"
    lines = [l[:-1] if l.endswith("\r") else l for l in text.split("\n")]
    if lines and lines[-1] == "":
        lines.pop()
    heads = [i for i, l in enumerate(lines) if re.match(r"\s*\[wiimote1\]", l, re.I)]
    if len(heads) > 1:
        return None
    if not heads:
        lines.append("[Wiimote1]")
    head = heads[0] if heads else len(lines) - 1
    end = next((i for i in range(head + 1, len(lines)) if lines[i].strip().startswith("[")), len(lines))
    kept, has = [], set()
    for l in lines[head + 1:end]:
        k, eq, v = l.partition("=")
        k, v = k.strip(), v.strip()
        if eq and k and not k.startswith(("#", ";")):
            bind = k.lower().startswith(tuple(p.lower() for p in BIND_PREFIXES))
            if bind and v:
                return None
            if k in IMU_DEFAULT and v == "`Android/0/Device Sensors:%s`" % IMU_DEFAULT[k]:
                continue
            if bind:
                continue
            if k in ("Options/Sideways Wiimote", "Options/Upright Wiimote"):
                continue
            if k == "Extension":
                l = "Extension = Nunchuk" if v != "Nunchuk" else l
            has.add(k)
        kept.append(l)
    tail = []
    while kept and not kept[-1].strip():
        tail.insert(0, kept.pop())
    for k, v in PROFILES["Thimsy Nunchuk"][1]:
        if k in ("Device", "Extension", "Rumble/Motor") and k in has:
            continue
        kept.append("%s = %s" % (k, v.replace(PAD, pad)))
    lines[head + 1:end] = kept + tail
    return "".join(l + eol for l in lines)


def apply_files(out_dir, card, pad="Thimsy Player 1", wiimote=None):
    """The owner's files for a device with Dolphin's Config and GameSettings moved to the card.
    Returns the manifest's lines."""
    games = load_games()
    base = "/storage/%s/emulator_config/dolphin" % card
    lines = []
    if wiimote:   # first: a refusal leaves out_dir as it was
        with open(wiimote, encoding="utf-8", newline="") as f:
            filled = fill_wiimote1(f.read(), pad)
        if filled is None:
            sys.exit("%s: Wii Remote 1 binds something already, or is there twice; nothing written" % wiimote)
    os.makedirs(os.path.join(out_dir, "Profiles", "Wiimote"), exist_ok=True)
    os.makedirs(os.path.join(out_dir, "GameSettings"), exist_ok=True)
    for name in PROFILES:
        for player in range(1, 5):
            suffix = "" if player == 1 else " P%d" % player
            local = os.path.join("Profiles", "Wiimote", name + suffix + ".ini")
            with open(os.path.join(out_dir, local), "w", encoding="utf-8", newline="\n") as f:
                f.write(profile_text_for(name, player).replace(PAD, pad))
            lines.append("%s\t%s/Config/Profiles/Wiimote/%s%s.ini"
                         % (local.replace(os.sep, "/"), base, name, suffix))
    for g in games["games"]:
        if g["profile"] == "default":
            continue
        local = os.path.join("GameSettings", g["id3"] + ".ini")
        with open(os.path.join(out_dir, local), "w", encoding="utf-8", newline="\n") as f:
            f.write(game_text(g))
        lines.append("%s\t%s/GameSettings/%s.ini" % (local.replace(os.sep, "/"), base, g["id3"]))
    if wiimote:
        with open(os.path.join(out_dir, "WiimoteNew.ini"), "w", encoding="utf-8", newline="") as f:
            f.write(filled)
        lines.append("WiimoteNew.ini\t%s/Config/WiimoteNew.ini" % base)
    with open(os.path.join(out_dir, "manifest.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("".join(l + "\n" for l in lines))
    return lines


def main(argv):
    if argv[1:2] == ["--apply"] and len(argv) >= 4:
        opts = dict(zip(argv[4::2], argv[5::2]))
        if len(argv[4:]) % 2 or set(opts) - {"--pad", "--wiimote"}:
            sys.exit(__doc__)
        lines = apply_files(argv[2], argv[3], opts.get("--pad", "Thimsy Player 1"), opts.get("--wiimote"))
        print("wii_layouts: %d files and manifest.txt in %s" % (len(lines), argv[2]))
        return 0
    if argv[1:2] not in (["--write"], ["--check"]) or len(argv) > 3:
        sys.exit(__doc__)
    want = wanted(argv[2] if len(argv) == 3 else None)
    stale = check(want)
    if argv[1] == "--check":
        problems = profile_problems({n: p[1] for n, p in PROFILES.items()}) + action_problems(load_games())
        if problems:
            print("wii_layouts: " + "; ".join(problems))
            return 1
        if stale:
            print("wii_layouts: out of date: " + ", ".join(stale))
            return 1
        print("wii_layouts: checked %d files" % len(want))
        return 0
    write(want)
    print("wii_layouts: wrote %d files (%d changed)" % (len(want), len(stale)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
