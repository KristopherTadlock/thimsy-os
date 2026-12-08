"""Controller Bindings' texts fit Nano's screens (TODO.md, Controller Bindings explanation). Its
description (naming the hotkey combo chosen, or the one for Hotkey Combo Off) and Hotkey Combo's
(hotkey_combo_plan.md 2.1) wrap into 4 lines at 640x480, 720x720 and 1280x720, and into the line cap
at 480x640, in every language with the widest function button name and combo, no line wider than the
box. The toast "Games get <the combo>" fits the XMB clock bar without scrolling. So do dual screen mode's Switch Screen Button description and its notice
"Swap Screens comes later" (dual_screen_43_plan.md 4.3), and Output Resolution's description, its
"(native)" entry and its Auto row (auto_native_resolution_plan.md; the choices in the PS3 side panel).
And the dock notices (item docknotice, NanoMenuMtp.cpp's renderDockNotice) fit the centred message box
on one line each, in every language, with the line that says how to close them (item docknotice2). So do External Display's Main Screen and Controller Focus
(item dualscreen2): their descriptions in 4 lines, their choices in the side panel, and what Nano says
about the main screen in the message box. So do Move to Other Screen's messages (dual_screen_43_plan.md
section 6), one line each in the message box.

Uses Nano's own wrap (NanoTextWrap.cpp as patches/thimsy/0001-thimsy.patch creates it, built with
g++ beside tests/fixtures/nano_textwrap/fit.cpp) and the device's fonts from the AOSP tree, measured
as measureText does: each advance rounded to whole pixels at the raster size. The geometry is
layoutCompute's (NanoMenuPS3Layout.cpp), drawDesc's and drawPhotoBanner's at the default menu zoom
1.12 and Font Size 1.0. Arabic is measured by its base letters, unshaped: a close stand-in.
"""
import json
import math
import os
import re
import shutil
import struct
import tempfile

from tests import util
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement

PATCH = arrangement.PATCH
NANO = "frameworks/base/cmds/gammaos-nano"
REL_MENU = NANO + "/NanoMenuPS3Menu.cpp"
REL_I18N = NANO + "/ps3xmb/i18n/"
DRIVER = os.path.join(util.TESTS, "fixtures", "nano_textwrap", "fit.cpp")
DEVICE_KEYS = os.path.join(util.MODS, "device-keys.json")
# Nano's face chain (openFontFaces), in the AOSP tree.
FONTS = (NANO + "/ps3xmb/fonts/ps3-rodin-regular.ttf",
         "external/roboto-fonts/Roboto-Regular.ttf",
         "external/noto-fonts/notosanscjk/NotoSansCJK-Regular.ttc",
         "external/noto-fonts/notonaskharabic/NotoNaskhArabic-Regular.ttf",
         "external/noto-fonts/notosansthai/NotoSansThai-Regular.ttf",
         "external/noto-fonts/notosanshebrew/NotoSansHebrew-Regular.ttf")

# comboText: %1$s the function button, %2$s the hotkey combo; the Off variant names the button only.
DESC = ("Off until restart: games get %2$s. Shortcuts, hold to quit, browser controls, mouse mode stop. "
        "%1$s opens this menu.")
DESC_OFF = "Off until restart: browser controls and mouse mode stop. %s opens this menu."
HOTKEYS = ("In a game, the buttons shown work like %s for hotkeys; holding them 3 s quits. If a game needs "
           "them, choose another or Off.")
TOAST = "Games get %s"   # comboName
QUIT = ("%1$s + this button closes the game and returns to the menu, as holding the %1$s button for 3 "
        "seconds does. The emulator saves first where it can. Off by default.")
# The combos Hotkey Combo offers, by their names in texts (NanoHotkeyCombo.h label).
COMBOS = ("Start + Select", "L3 + R3")
# Dual screen mode: the Switch Screen Button is kept for Swap Screens; until then the main screen glows
# and Nano's menus show a notice (NanoMenuOverlay.cpp's screenSwap).
SWAP_DESC = ("In Dual Screen, %s + this button is kept for Swap Screens. For now it only makes the main "
             "screen glow.")
SWAP_TOAST = "Swap Screens comes later"
REL_OVERLAY = NANO + "/NanoMenuOverlay.cpp"
# Output Resolution (auto_native_resolution_plan.md): its description, the mark on the entry at the
# monitor's own resolution, and the Auto row naming what Auto picks, in the side-panel chooser.
REL_MONMODE = NANO + "/NanoMenuMonitorMode.cpp"
MON_DESC = ("Auto uses the monitor's own resolution at 60 Hz, or 1920 x 1080 on a 4K screen. A new mode shows for "
            "15 s; choose Keep to keep it.")
MON_DESC_OLD = ("Sets the resolution and refresh rate the monitor runs at. Auto runs it at 1920 x 1080 at 60 Hz when "
                "it has that, else at its mode nearest to that. A new mode shows for 15 seconds and is kept only if "
                "you choose Keep.")
NATIVE = "%s (native)"
AUTO = "Auto (%s)"
# The entries that can carry the mark (kEntries; monmode::nativeIndex marks the one nearest 60 Hz at the
# native size, and the driver offers 1080p60 whenever a monitor lists 1080p, so never 1080p 120Hz).
NATIVE_LABELS = ("4K60 (4:2:0)", "4K30", "2560 x 1440", "1920 x 1080", "1280 x 720")
AUTO_PICKS = ("2560 x 1440", "1920 x 1080")   # what Auto runs a monitor at under the plan's rules
# Auto at a rate other than 60 Hz (autores-1: 1440p50 before 1080p60; test 42's 1080p50), as
# NanoMenuMonitorMode.cpp's modeLabel words it ("%s at %s", "%s Hz"), and the renderer's floor:
# a choice wider than its room is drawn smaller, but never under 0.6 of full size.
AT, HZ = "%s at %s", "%s Hz"
AUTO_RATE_PICKS = (("2560 x 1440", "50"), ("1920 x 1080", "50"))
CHOICE_FLOOR = 0.6
# The dock notices (item docknotice): two lines each, in NanoMenuMtp.cpp's renderDockNotice, the first at
# the launch message's large size and the second at its small size. Since build 44 (item docknotice2) a
# third line at the small size says how to close it (themeButtonText keeps or shortens Cross and Circle).
REL_MTP = NANO + "/NanoMenuMtp.cpp"
DOCK_NOTICES = (("The dock needs its own charger",
                 "Plug the charger into the dock first, then the dock into the device"),
                ("Plug the dock in again",
                 "Unplug the dock, then plug it in again with the charger in the dock"))
DOCK_HINT = "Press Cross or Circle to close"
OLD = ("Off: the controller reaches apps as a plain gamepad, with no browser controls or Start + Select "
       "hotkeys. The %s button still works. On again after a restart.",
       "On: in a game, Start + Select works like the %s button for hotkeys (Start + Select + R1 saves), and "
       "holding Start + Select for 3 seconds closes the game. The game still sees Start and Select. In the "
       "menus, Start + Select always opens the Quick Menu.",
       # retired with Start + Select Hotkeys (hotkey_combo_plan.md 6.10)
       "Start + Select Hotkeys",
       "On: Start + Select works like %s for hotkeys; hold it to quit. If a game needs it, turn off "
       "Controller Bindings (Quick Menu).",
       "Off until restart: games get Start + Select. Shortcuts, hold to quit, browser controls, mouse mode "
       "stop. %s opens this menu.",
       "%1$s + this button closes the game and returns to the menu, as holding the %1$s button or Start + "
       "Select for 3 seconds does. The emulator saves first where it can. Off by default.",
       "Games get Start + Select")
# External Display's Main Screen and Controller Focus (item dualscreen2, NanoMenuMonitorMode.cpp): the
# descriptions, the choices of both side panels, and the messages (showXmbMessage, one line each; the
# refusals are in NanoScreenChoice.h's mainRefusalMessage).
REL_CHOICE = NANO + "/NanoScreenChoice.h"
MAIN_DESC = ("The screen for games, the home and the controller in Dual Screen. The built-in screen shows for "
             "15 s; choose Keep to keep it.")
FOCUS_DESC = ("Where the controller goes in Dual Screen. Top Screen is the monitor, Bottom Screen the built-in "
              "screen. Touch goes to the screen you touch.")
MAIN_CHOICES = ("Monitor", "Built-in Screen", "Main Screen", "Top Screen", "Bottom Screen")
MAIN_MESSAGES = ("The built-in screen is the main screen", "Make the monitor the main screen first",
                 "Close the game to change the main screen")
MAIN_REFUSALS = ("Close the game's second screen first", "Close the game to change the main screen",
                 "Wait a moment, then try again", "The main screen could not be changed")
MAIN_KEEP = ("Keep This Main Screen?",
             "The built-in screen is now the main screen. The monitor is main again in %d s.")
# Move to Other Screen (NanoMoveApp.h's refusalMessage, NanoMenuOverlay.cpp's moveAppRequest): the new
# messages, shown like the Main Screen refusals; it also says two of those.
REL_MOVEAPP = NANO + "/NanoMoveApp.h"
MOVE_MESSAGES = ("Games stay on the main screen", "Nothing to move", "This app can't change screens",
                 "Close the other screen's app first")
MOVE_ROW = "Move to Other Screen"
# The arcade settings (arcade_controls_plan.md 6.4, phase 5): Game Options > Arcade Layout and Gamepad
# Settings > Buttons > Neo Geo Layout, their choices in the side panel (Arcade Layout cycles; its
# choice shows as the row's value and in the message), and the message naming the choice.
ARC_DESC = ("Auto evens out the arcade cores' layouts. Core default keeps the core's own. A remap you save in "
            "RetroArch always wins.")
NEO_DESC = ("Neo Geo games' A B C D. NEOGEO mini: A left, B bottom, C top, D right. Classic: A bottom, B right, "
            "C left, D top.")
ARC_LABELS = ("Arcade Layout", "Neo Geo Layout")
ARC_CHOICES_NEW = ("Core default", "Fight pad", "NEOGEO mini")
ARC_CHOICES_OLD = ("Auto", "Classic")
# Screens the descriptions must fit in 4 lines, and the portrait one where the cap is larger.
SCREENS = ((640, 480), (720, 720), (1280, 720))
PORTRAIT = (480, 640)
VW, VH = 1920.0, 1080.0
UI_ZOOM = 1.12   # persist.gammaos.nano.ps3xmb.uiscale's default


class Font:
    """The advances and character map of a TrueType font (the first face of a collection)."""

    def __init__(self, path):
        d = util.slurp(path)
        off = struct.unpack(">I", d[12:16])[0] if d[:4] == b"ttcf" else 0
        u16 = lambda o: struct.unpack(">H", d[o:o + 2])[0]
        s16 = lambda o: struct.unpack(">h", d[o:o + 2])[0]
        u32 = lambda o: struct.unpack(">I", d[o:o + 4])[0]
        tables = {d[off + 12 + 16 * i:off + 16 + 16 * i].decode("latin1"): u32(off + 20 + 16 * i)
                  for i in range(u16(off + 4))}
        self.upem = u16(tables["head"] + 18)
        hmtx = tables["hmtx"]
        self.adv = [u16(hmtx + 4 * i) for i in range(u16(tables["hhea"] + 34))]
        self.cmap = {}
        cm = tables["cmap"]
        subs = {(u16(cm + 4 + 8 * i), u16(cm + 6 + 8 * i)): cm + u32(cm + 8 + 8 * i) for i in range(u16(cm + 2))}
        for key in ((3, 10), (0, 6), (0, 4), (3, 1), (0, 3)):
            if key not in subs:
                continue
            o = subs[key]
            if u16(o) == 12:
                for g in range(u32(o + 12)):
                    start, end, glyph = u32(o + 16 + 12 * g), u32(o + 20 + 12 * g), u32(o + 24 + 12 * g)
                    for c in range(start, end + 1):
                        self.cmap[c] = glyph + c - start
                break
            if u16(o) == 4:
                n = u16(o + 6) // 2
                ends, starts = o + 14, o + 16 + 2 * n
                deltas, ranges = starts + 2 * n, starts + 4 * n
                for i in range(n):
                    e, s, delta, ro = u16(ends + 2 * i), u16(starts + 2 * i), s16(deltas + 2 * i), u16(ranges + 2 * i)
                    for c in range(s, min(e, 0xFFFE) + 1):
                        g = (c + delta) & 0xFFFF if not ro else u16(ranges + 2 * i + ro + 2 * (c - s))
                        if ro and g:
                            g = (g + delta) & 0xFFFF
                        if g:
                            self.cmap[c] = g
                break

    def advance(self, cp):
        g = self.cmap[cp]
        return self.adv[min(g, len(self.adv) - 1)]


def advance_px(chain, cp, px):
    """measureText's advance of CP at raster size PX: the first face that has it, else '?'."""
    face = next((f for f in chain if cp in f.cmap), None)
    if face is None:
        face, cp = chain[0], ord("?")
    return math.floor(face.advance(cp) * px / face.upem + 0.5)


def raster(em):
    return max(6, min(64, int(math.floor(em + 0.5))))


def width(chain, text, em):
    px = raster(em)
    return sum(advance_px(chain, ord(c), px) for c in text)


def layout(w, h):
    """layoutCompute at the default menu zoom: scale, offsets and the frame fit."""
    portrait = h > w and abs(w / h - 1) >= 0.001
    if portrait:
        pz = max(1.3, min(2.2, 1050.0 / w))
        base = (w / VW) * pz
        fit = (w / base) / VW
        xc = 1 - (1 - fit) * 0.56
        voffw = h * 0.44 - 515.0 * base
    else:
        base = h / VH
        fit = (w / base) / VW
        xc = fit if fit >= 1 else 1 - (1 - fit) * 0.56
        voffw = (h - VH * base) * 0.5
    vfit = (h / base) / VH
    voff = voffw / base
    boost = min(1.5, 1 + max(0.0, 540.0 - min(w, h)) / 300.0)
    xshift = (0.75 - fit) * VW * 0.34 if fit < 0.74 else 0.0
    gs, ox, oy = base, 0.0, voffw
    gs_ui = gs * UI_ZOOM
    ox += gs * VW * fit * 0.5 * (1 - UI_ZOOM)
    oy += gs * (voff + VH * vfit * 0.5) * (1 - UI_ZOOM)
    return dict(s=gs_ui, ox=ox, oy=oy, fit=fit, xc=xc, xshift=xshift, voff=voff, desc=22.0 * boost)


def desc_geometry(w, h):
    """drawDesc's box for a submenu item's description: maxW, em, first baseline, line height."""
    g = layout(w, h)
    dev_x = lambda v: g["s"] * v + g["ox"]
    tx = dev_x((683.0 + 60.0) * g["xc"] - g["xshift"])
    right = min(dev_x((VW - 80.0) * g["fit"]), w - g["s"] * 80.0)
    em = g["s"] * g["desc"]
    y0 = g["s"] * (515.0 + 38.0) + g["oy"]
    return dict(maxW=max(40.0, right - tx), em=em, y0=y0, lineH=g["s"] * g["desc"] * 1.12, descent=0.2 * em)


def toast_geometry(w, h):
    """drawPhotoBanner on the XMB: the text size and the width of the clock bar shown on screen."""
    g = layout(w, h)
    shift = VW * (g["fit"] - 1)
    dx = 0.0
    if -g["voff"] < 0:
        dx = (w - g["s"] * 8 - g["ox"]) / g["s"] - (VW + 4 + shift)
    left, right = g["s"] * (1329 + shift + dx) + g["ox"], g["s"] * (VW + 4 + shift + dx) + g["ox"]
    pad = g["s"] * 57 * 0.42
    return dict(em=g["s"] * 26, visible=min(right - left - 2 * pad, w - (left + pad)))


def side_panel_geometry(w, h):
    """renderPs3Dialog's side-panel chooser, opened: the selected row's em (26 virtual px times
    ps3DlgFontBoost) and the room from its text x to the screen's right edge, past which a choice
    is drawn smaller."""
    g = layout(w, h)
    d = min(w, h)
    boost = 1.0 if d >= 700 else 1.3 if d <= 480 else 1 + (700.0 - d) / 220.0 * 0.3
    text_x = (1100.0 if g["xc"] < 0.999 else 1340.0) * g["xc"] - g["xshift"]
    tx = g["s"] * text_x + g["ox"]
    return dict(em=g["s"] * 26.0 * boost, room=w - g["s"] * 12.0 - tx)


def fill(fmt, name, combo=None):
    """fnText: the function button's name in place of %s or %1$s; comboText also the combo's in place
    of %2$s."""
    if combo is not None:
        fmt = fmt.replace("%2$s", combo)
    return re.sub(r"%(?:1\$)?s", lambda _m: name, fmt)


def button_names():
    """Every function button name devkeys::functionPrompt can give, from mods/device-keys.json."""
    table = json.loads(util.slurp(DEVICE_KEYS, text=True))
    names = {"Anbernic", "Back"}
    for entry in [table["default"]] + table["devices"]:
        keys = entry.get("back" if entry.get("fallback") == "back" else "function") or []
        if keys:
            names.add(keys[0].get("prompt") or keys[0]["label"])
    return sorted(names)


def literals(text):
    """The C string literals of TEXT, adjacent ones joined."""
    out, cur, pos = [], None, 0
    for m in re.finditer(r'"((?:[^"\\\n]|\\.)*)"', text):
        if cur is not None and text[pos:m.start()].strip() == "":
            cur += m.group(1)
        else:
            if cur is not None:
                out.append(cur)
            cur = m.group(1)
        pos = m.end()
    if cur is not None:
        out.append(cur)
    return out


def translations(sections, key):
    """{language: the translation of KEY the patch adds} for each i18n file the patch changes."""
    out = {}
    pattern = re.compile(r'^\+ %s: ("(?:[^"\\]|\\.)*"),?$' % re.escape(json.dumps(key, ensure_ascii=False)),
                         re.M)
    for rel, lines in sections.items():
        if rel.startswith(REL_I18N) and rel.endswith(".json"):
            m = pattern.search("\n".join(lines))
            out[rel[len(REL_I18N):-5]] = json.loads(m.group(1)) if m else None
    return out


class Strings(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sections = monaudio.sections(util.slurp(PATCH, text=True))

    def test_the_menu_uses_them(self):
        added = literals(monaudio.added(self.sections[REL_MENU]))
        for key in (DESC, DESC_OFF, HOTKEYS, TOAST, QUIT, "Hotkey Combo"):
            self.assertIn(key, added)
        for key in OLD:
            self.assertNotIn(key, added)
        self.assertIn(SWAP_DESC, added)
        self.assertIn(SWAP_TOAST, literals(monaudio.added(self.sections[REL_OVERLAY])))
        monitor = literals(monaudio.added(self.sections[REL_MONMODE]))
        for key in (MON_DESC, NATIVE, AUTO):
            self.assertIn(key, monitor)
        self.assertNotIn(MON_DESC_OLD, monitor)

    def test_the_toast_is_for_turning_bindings_off(self):
        """The toast shows when Controller Bindings is committed as Off ("0"), not for other rows, and
        names the hotkey combo; with Hotkey Combo Off games gain nothing, and the toast is the usual one."""
        added = monaudio.added(self.sections[REL_MENU])
        self.assertRegex(added, r'bindingsOff = !strcmp\(b->key, "sys\.gammaos\.bindings\.enabled"\) '
                                r'&& v == "0";')
        self.assertIn("const bool gamesGetCombo = bindingsOff && devkeys::hotkeyCombo().enabled;", added)
        self.assertRegex(added, r'photoShowBanner\(gamesGetCombo \? comboName\("%s"\) : '
                                r'std::string\(trDyn\("Setting changed"\)\)\)' % re.escape(TOAST))

    def test_the_line_cap_uses_the_settled_label(self):
        """drawDesc's line cap comes from the active label's settled place, so it holds while the
        list scrolls (the drawn lines follow the label)."""
        added = monaudio.added(self.sections[REL_MENU])
        self.assertIn("const float capY0 = ps3::devY(ps3::ITEM_FOCUS_Y) + ps3::devS(ps3::ITEM_DESC_OFFSET);",
                      added)
        self.assertRegex(added, r"textwrap::descLineCap\(\(float\)mWidth, \(float\)mHeight, capY0,")

    def test_every_language_translates_them(self):
        langs = [p for p in self.sections if p.startswith(REL_I18N) and p.endswith(".json")]
        self.assertEqual(len(langs), 21)
        conv = re.compile(r"%(?:[0-9]+\$)?s")
        for key in (DESC, DESC_OFF, HOTKEYS, TOAST, QUIT, SWAP_DESC, SWAP_TOAST, MON_DESC, NATIVE):
            for lang, text in translations(self.sections, key).items():
                self.assertTrue(text and text.strip(), f"{lang}: {key!r} is not translated")
                self.assertEqual(sorted(conv.findall(text)), sorted(conv.findall(key)), (lang, key))
                self.assertEqual(len(re.findall(r"%", text)), key.count("%"), (lang, key))
                self.assertNotIn("Start + Select", text, (lang, key))
        for key in OLD + (MON_DESC_OLD,):
            for lang, text in translations(self.sections, key).items():
                self.assertIsNone(text, f"{lang} still has the old {key[:30]!r}")


class Fit(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sections = monaudio.sections(util.slurp(PATCH, text=True))
        paths = [os.path.join(util.AOSP, rel) for rel in FONTS]
        cls.chain = [Font(p) for p in paths] if all(map(os.path.isfile, paths)) else None

    def setUp(self):
        super().setUp()
        if self.chain is None:
            self.skipTest("the device fonts aren't in the AOSP tree ($AOSP)")

    def texts(self, key):
        """(language, text) for English and each translation of KEY."""
        found = translations(self.sections, key)
        return [("en", key)] + sorted((lang, text) for lang, text in found.items() if text)

    def widest(self, fmt, em):
        combos = COMBOS if "%2$s" in fmt else (None,)
        return max((fill(fmt, n, c) for n in button_names() for c in combos), key=lambda t: width(self.chain, t, em))

    def test_toast_fits_without_scrolling(self):
        bad = []
        for w, h in SCREENS + (PORTRAIT,):
            g = toast_geometry(w, h)
            texts = [(lang, fill(t, c)) for lang, t in self.texts(TOAST) for c in COMBOS] + self.texts(SWAP_TOAST)
            for lang, text in texts:
                px = width(self.chain, text, g["em"])
                if px > g["visible"]:
                    bad.append(f"{lang} {w}x{h} {text!r}: {px} px of {g['visible']:.0f}")
        self.assertEqual(bad, [])

    def test_output_resolution_choices_fit(self):
        """Output Resolution's "(native)" entry, with any label that can carry it, and its Auto row,
        with what Auto picks, are drawn at full size in the side-panel chooser (not made smaller to
        fit) at 640x480, 720x720 and 1280x720. Not at 480x640: its 150 px leave no room even for
        "Auto (1920 x 1080)" in English, so there the chooser draws every such row smaller."""
        bad = []
        for w, h in SCREENS:
            g = side_panel_geometry(w, h)
            texts = [(lang, fill(fmt, label)) for lang, fmt in self.texts(NATIVE) for label in NATIVE_LABELS]
            texts += [(lang, fill(fmt, label)) for lang, fmt in self.texts(AUTO) for label in AUTO_PICKS]
            for lang, text in texts:
                px = width(self.chain, text, g["em"])
                if px > g["room"]:
                    bad.append(f"{lang} {w}x{h} {text!r}: {px} px of {g['room']:.0f}")
        self.assertEqual(bad, [])

    def test_output_resolution_rate_rows_fit(self):
        """The Auto row with a pick at another rate ("Auto (2560 x 1440 at 50 Hz)") may be drawn
        smaller in the side-panel chooser, but stays above the renderer's floor, so it is never cut
        off, at 640x480, 720x720 and 1280x720. Not at 480x640, as test 42's "Auto (1920 x 1080 at
        50 Hz)" already wasn't."""
        at = dict(self.texts(AT))
        hz = dict(self.texts(HZ))
        bad = []
        for w, h in SCREENS:
            g = side_panel_geometry(w, h)
            for lang, fmt in self.texts(AUTO):
                for size, rate in AUTO_RATE_PICKS:
                    rate_words = hz.get(lang, HZ) % rate
                    label = at.get(lang, AT).replace("%s", size, 1).replace("%s", rate_words, 1)
                    text = fill(fmt, label)
                    px = width(self.chain, text, g["em"])
                    if px * CHOICE_FLOOR > g["room"]:
                        bad.append(f"{lang} {w}x{h} {text!r}: {px} px of {g['room']:.0f}")
        self.assertEqual(bad, [])

    def test_descriptions_fit(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        patch = util.slurp(PATCH, text=True)
        work = tempfile.mkdtemp(prefix="thimsy-textfit-")
        try:
            srcs = []
            for name in ("NanoTextWrap.h", "NanoTextWrap.cpp"):
                text = arrangement.new_file(patch, f"{NANO}/{name}")
                self.assertIsNotNone(text, f"the patch doesn't create {name}")
                srcs.append(os.path.join(work, name))
                with open(srcs[-1], "w", encoding="utf-8") as f:
                    f.write(text)
            exe = os.path.join(work, "fit")
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", work, DRIVER,
                                    srcs[1], "-o", exe], timeout=300))
            bad = []
            for w, h in SCREENS + (PORTRAIT,):
                bad += self.check_screen(exe, work, w, h)
            self.assertEqual(bad, [])
        finally:
            util.rmtree(work)

    def check_screen(self, exe, work, w, h):
        g = desc_geometry(w, h)
        cases = []
        for key in (DESC, DESC_OFF, HOTKEYS, SWAP_DESC, MON_DESC, MAIN_DESC, FOCUS_DESC, ARC_DESC, NEO_DESC):
            for lang, text in self.texts(key):
                cases.append((lang, key[:12], self.widest(text, g["em"])))
        px = raster(g["em"])
        cps = sorted({ord(c) for _l, _k, t in cases for c in t} | {ord("."), ord(" ")})
        lines = [str(len(cps))] + [f"{cp} {advance_px(self.chain, cp, px)}" for cp in cps]
        geo = f"{g['maxW']:.3f} {w} {h} {g['y0']:.3f} {g['lineH']:.3f} {g['descent']:.3f}"
        lines += [f"{geo}\t{text}" for _l, _k, text in cases]
        path = os.path.join(work, f"cases-{w}x{h}.txt")
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(lines) + "\n")
        out = self.assertOk(util.run([exe, path])).stdout.split("\n")
        bad = []
        for (lang, key, text), row in zip(cases, out):
            needed, cap, _shown, widest = row.split()
            limit = 4 if (w, h) in SCREENS else int(cap)
            if int(needed) > limit or float(widest) > g["maxW"]:
                bad.append(f"{lang} {w}x{h} {key!r}: {needed} lines of {limit}, widest {widest} of "
                           f"{g['maxW']:.0f} px")
        self.assertEqual(len(out), len(cases) + 1)
        return bad

    def test_geometry_matches_the_measured_screens(self):
        """The model's numbers TODO.md gives: the 4th line ends at about y 294 at 640x480, and the
        description box is 321 px wide there, 376 px at 720x720 and 260 px at 480x640."""
        g = desc_geometry(640, 480)
        self.assertAlmostEqual(g["y0"] + 3 * g["lineH"] + 0.25 * g["em"], 294, delta=1.5)
        for (w, h), box in (((640, 480), 321), ((720, 720), 376), ((480, 640), 260)):
            self.assertAlmostEqual(desc_geometry(w, h)["maxW"], box, delta=1.5)
        self.assertAlmostEqual(toast_geometry(640, 480)["visible"], 244, delta=1.5)


def message_geometry(w, h):
    """renderLaunchBusyToast's box (showXmbMessage): each line's em and the room for the wider line,
    the box centred and no wider than the screen. No wrap: one line each."""
    sf = max(0.5, min(w / 1080.0, h / 720.0))
    return dict(em1=16 * 2.5 * sf, em2=16 * 1.5 * sf, room=w - 2 * 24.0 * sf)


class MainScreen(util.TestCase):
    """Main Screen and Controller Focus (item dualscreen2): Nano uses the strings, every language
    translates them, and the choices and messages fit (the descriptions are in Fit)."""

    @classmethod
    def setUpClass(cls):
        cls.sections = monaudio.sections(util.slurp(PATCH, text=True))
        paths = [os.path.join(util.AOSP, rel) for rel in FONTS]
        cls.chain = [Font(p) for p in paths] if all(map(os.path.isfile, paths)) else None

    def test_nano_uses_them(self):
        monitor = literals(monaudio.added(self.sections[REL_MONMODE]))
        for key in (MAIN_DESC, FOCUS_DESC) + MAIN_MESSAGES + MAIN_KEEP:
            self.assertIn(key, monitor)
        choice = literals(monaudio.added(self.sections[REL_CHOICE]))
        for key in MAIN_REFUSALS:
            self.assertIn(key, choice)

    def test_every_language_translates_them(self):
        conv = re.compile(r"%(?:[0-9]+\$)?[sd]")
        keys = (MAIN_DESC, FOCUS_DESC, "Main Screen", "Controller Focus") + MAIN_MESSAGES + MAIN_REFUSALS + MAIN_KEEP
        for key in keys:
            found = translations(self.sections, key)
            self.assertEqual(len(found), 21, key)
            for lang, text in found.items():
                self.assertTrue(text and text.strip(), f"{lang}: {key!r} is not translated")
                self.assertNotEqual(text, key, f"{lang}: {key!r} is English")
                self.assertEqual(conv.findall(text), conv.findall(key), (lang, key))
                self.assertEqual(text.count("%"), key.count("%"), (lang, key))

    def texts(self, key):
        found = translations(self.sections, key)
        return [("en", key)] + sorted((lang, text) for lang, text in found.items() if text)

    def existing(self, key):
        """KEY in English and in each language file as the patch leaves it (a string Nano had)."""
        out = [("en", key)]
        for rel, lines in sorted(self.sections.items()):
            if rel.startswith(REL_I18N) and rel.endswith(".json"):
                m = re.search(r'^[ +] %s: ("(?:[^"\\]|\\.)*"),?$' % re.escape(json.dumps(key, ensure_ascii=False)),
                              "\n".join(lines), re.M)
                if m:
                    out.append((rel[len(REL_I18N):-5], json.loads(m.group(1))))
        return out

    def test_choices_fit_the_side_panel(self):
        """Both side panels' choices are drawn at full size at 640x480, 720x720 and 1280x720."""
        if self.chain is None:
            self.skipTest("the device fonts aren't in the AOSP tree ($AOSP)")
        bad = []
        for w, h in SCREENS:
            g = side_panel_geometry(w, h)
            for key in MAIN_CHOICES:
                texts = self.texts(key) if key == "Main Screen" else self.existing(key)
                for lang, text in texts:
                    px = width(self.chain, text, g["em"])
                    if px > g["room"]:
                        bad.append(f"{lang} {w}x{h} {text!r}: {px} px of {g['room']:.0f}")
        self.assertEqual(bad, [])

    def test_messages_fit(self):
        """Each message fits the message box on one line at 640x480, 720x720, 1280x720 and 480x640."""
        if self.chain is None:
            self.skipTest("the device fonts aren't in the AOSP tree ($AOSP)")
        bad = []
        for w, h in SCREENS + (PORTRAIT,):
            g = message_geometry(w, h)
            for key in sorted(set(MAIN_MESSAGES + MAIN_REFUSALS)):
                for lang, text in self.texts(key):
                    px = width(self.chain, text, g["em1"])
                    if px > g["room"]:
                        bad.append(f"{lang} {w}x{h} {text!r}: {px} px of {g['room']:.0f}")
        self.assertEqual(bad, [])


def shipped_translations(sections, key):
    """{language: the translation of KEY as the release ships it} for each i18n file the patch
    changes, for a key BASE may have already (one Nano had before): the patch's line where it adds
    one; None where it drops the key; else BASE's, from the AOSP tree's copy of the file (the patch
    leaves that line alone, so a tree synced to this patch or to BASE has it). {} when the tree has
    no i18n files."""
    out = translations(sections, key)
    needle = json.dumps(key, ensure_ascii=False) + ":"
    for rel, lines in sections.items():
        lang = rel[len(REL_I18N):-5]
        if not (rel.startswith(REL_I18N) and rel.endswith(".json")) or out.get(lang) is not None:
            continue
        if any(line.startswith("-") and needle in line for line in lines):
            continue   # dropped
        path = os.path.join(util.AOSP, rel)
        if not os.path.isfile(path):
            return {}
        with open(path, encoding="utf-8") as f:
            out[lang] = json.load(f).get(key)
    return out


class MoveApp(util.TestCase):
    """Move to Other Screen: Nano uses the strings, every language translates them, and the
    messages fit the message box on one line."""

    @classmethod
    def setUpClass(cls):
        cls.sections = monaudio.sections(util.slurp(PATCH, text=True))
        paths = [os.path.join(util.AOSP, rel) for rel in FONTS]
        cls.chain = [Font(p) for p in paths] if all(map(os.path.isfile, paths)) else None

    def test_nano_uses_them(self):
        header = literals(arrangement.new_file(util.slurp(PATCH, text=True), REL_MOVEAPP))
        for key in MOVE_MESSAGES:
            self.assertIn(key, header)
        self.assertIn(MOVE_ROW, literals(monaudio.added(self.sections[REL_MENU])))

    def test_every_language_translates_them(self):
        for key in MOVE_MESSAGES + (MOVE_ROW,):
            found = translations(self.sections, key)
            self.assertEqual(len(found), 21, key)
            for lang, text in found.items():
                self.assertTrue(text and text.strip(), f"{lang}: {key!r} is not translated")
                self.assertNotEqual(text, key, f"{lang}: {key!r} is English")
                self.assertNotIn("%", text, (lang, key))

    def test_messages_fit(self):
        """Each message fits the message box on one line at 640x480, 720x720, 1280x720 and 480x640."""
        if self.chain is None:
            self.skipTest("the device fonts aren't in the AOSP tree ($AOSP)")
        bad = []
        for w, h in SCREENS + (PORTRAIT,):
            g = message_geometry(w, h)
            for key in MOVE_MESSAGES:
                found = translations(self.sections, key)
                for lang, text in [("en", key)] + sorted((l, t) for l, t in found.items() if t):
                    px = width(self.chain, text, g["em1"])
                    if px > g["room"]:
                        bad.append(f"{lang} {w}x{h} {text!r}: {px} px of {g['room']:.0f}")
        self.assertEqual(bad, [])


class ArcadeSettings(util.TestCase):
    """Game Options > Arcade Layout and Gamepad Settings > Neo Geo Layout (phase 5): Nano uses the
    strings, every language translates them, the choices fit the side panel and the message box (the
    descriptions are in Fit)."""

    @classmethod
    def setUpClass(cls):
        cls.sections = monaudio.sections(util.slurp(PATCH, text=True))
        paths = [os.path.join(util.AOSP, rel) for rel in FONTS]
        cls.chain = [Font(p) for p in paths] if all(map(os.path.isfile, paths)) else None

    def test_nano_uses_them(self):
        menu = literals(monaudio.added(self.sections[REL_MENU]))
        for key in (ARC_DESC, NEO_DESC) + ARC_LABELS:
            self.assertIn(key, menu)
        self.assertIn("mini:NEOGEO mini,classic:Classic", menu)
        remap = arrangement.new_file(util.slurp(PATCH, text=True), NANO + "/NanoArcadeRemap.cpp")
        for key in ("Auto", "Core default", "Fight pad"):
            self.assertIn('"%s"' % key, remap)

    def test_every_language_translates_them(self):
        conv = re.compile(r"%(?:[0-9]+\$)?[sd]")
        for key in (ARC_DESC, NEO_DESC) + ARC_LABELS + ARC_CHOICES_NEW:
            found = translations(self.sections, key)
            self.assertEqual(len(found), 21, key)
            for lang, text in found.items():
                self.assertTrue(text and text.strip(), f"{lang}: {key!r} is not translated")
                if key != "NEOGEO mini":   # SNK's product name
                    self.assertNotEqual(text, key, f"{lang}: {key!r} is English")
                self.assertEqual(conv.findall(text), conv.findall(key), (lang, key))

    def texts(self, key):
        found = translations(self.sections, key)
        return [("en", key)] + sorted((lang, text) for lang, text in found.items() if text)

    def test_choices_fit_the_side_panel(self):
        """The choices are drawn at full size at 640x480, 720x720 and 1280x720."""
        if self.chain is None:
            self.skipTest("the device fonts aren't in the AOSP tree ($AOSP)")
        bad = []
        for w, h in SCREENS:
            g = side_panel_geometry(w, h)
            for key in ARC_CHOICES_NEW + ARC_CHOICES_OLD:
                texts = self.texts(key) if key in ARC_CHOICES_NEW else MainScreen.existing(self, key)
                for lang, text in texts:
                    px = width(self.chain, text, g["em"])
                    if px > g["room"]:
                        bad.append(f"{lang} {w}x{h} {text!r}: {px} px of {g['room']:.0f}")
        self.assertEqual(bad, [])

    def test_message_fits(self):
        """Choosing an Arcade Layout shows its name under "Arcade Layout", each on one line."""
        if self.chain is None:
            self.skipTest("the device fonts aren't in the AOSP tree ($AOSP)")
        bad = []
        for w, h in SCREENS + (PORTRAIT,):
            g = message_geometry(w, h)
            for key, em in (("Arcade Layout", g["em1"]), ("Core default", g["em2"]), ("Fight pad", g["em2"])):
                for lang, text in self.texts(key):
                    px = width(self.chain, text, em)
                    if px > g["room"]:
                        bad.append(f"{lang} {w}x{h} {text!r}: {px} px of {g['room']:.0f}")
        self.assertEqual(bad, [])


class DockNotice(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sections = monaudio.sections(util.slurp(PATCH, text=True))
        paths = [os.path.join(util.AOSP, rel) for rel in FONTS]
        cls.chain = [Font(p) for p in paths] if all(map(os.path.isfile, paths)) else None

    def hint_translations(self):
        """The close line is one Nano had before (the BIOS dialog, the scraper): BASE translates it."""
        found = shipped_translations(self.sections, DOCK_HINT)
        if not found:
            self.skipTest("the AOSP tree ($AOSP) has no Nano i18n files")
        return found

    def test_nano_shows_them_translated(self):
        added = literals(monaudio.added(self.sections[REL_MTP]))
        for pair in DOCK_NOTICES + ((DOCK_HINT,),):
            for key in pair:
                self.assertIn(key, added)
                found = self.hint_translations() if key == DOCK_HINT else translations(self.sections, key)
                self.assertEqual(len(found), 21)
                for lang, text in found.items():
                    self.assertTrue(text and text.strip(), f"{lang}: {key!r} is not translated")
                    self.assertNotEqual(text, key, f"{lang}: {key!r} is English")
                    self.assertNotIn("%", text, (lang, key))

    def test_they_fit(self):
        """Each line fits the box at 640x480, 720x720, 1280x720 and 480x640."""
        if self.chain is None:
            self.skipTest("the device fonts aren't in the AOSP tree ($AOSP)")
        bad = []
        for w, h in SCREENS + (PORTRAIT,):
            g = message_geometry(w, h)
            for line1, line2 in DOCK_NOTICES:
                one = [("en", line1)] + sorted(translations(self.sections, line1).items())
                two = [("en", line2)] + sorted(translations(self.sections, line2).items())
                for (lang, a), (_l, b) in zip(one, two):
                    px = max(width(self.chain, a, g["em1"]), width(self.chain, b, g["em2"]))
                    if px > g["room"]:
                        bad.append(f"{lang} {w}x{h} {a!r} / {b!r}: {px} px of {g['room']:.0f}")
            for lang, text in [("en", DOCK_HINT)] + sorted(self.hint_translations().items()):
                px = width(self.chain, text, g["em2"])
                if px > g["room"]:
                    bad.append(f"{lang} {w}x{h} {text!r}: {px} px of {g['room']:.0f}")
        self.assertEqual(bad, [])


# Item sdmovegate (build 44): what Nano says while emulator files move to the microSD card. The lines
# of the copy modal (renderScrapeProgress) when a launch waits on the look after a game's move, the
# notice offering a big move (showXmbMessage), and the toast while a launch waits for the card.
REL_SDMOVE = NANO + "/NanoSdMove.cpp"
REL_SYSTEM = NANO + "/NanoMenuSystem.cpp"
MOVE_NOTES = ("%s starts once the move ends.", "Your game starts once the move ends.", "Try again once the move ends.",
              "The microSD card is slow: %s of %s moved.")
MOVE_OFFER = ("%s: %s of new files", "Move them with Game Settings > Move Emulator Files to microSD.")
CARD_WAIT = "Waiting for the microSD card..."
# The widest fillings: an app's label, nanofilejob::sizeText's longest form, the emulators of one offer.
MOVE_FILL = {MOVE_NOTES[0]: ("RetroArch",), MOVE_NOTES[3]: ("999.99 MB", "999.99 MB"),
             MOVE_OFFER[0]: ("hakuX, Dolphin", "999.99 MB")}


def modal_geometry(w, h):
    """renderScrapeProgress's small lines (0.85 of the scale): their em, and the panel's room as its
    status line has (0.9 of the panel, 0.62 of the screen)."""
    sf = max(0.5, min(w / 1080.0, h / 720.0))
    return dict(em=16 * 0.85 * sf, room=w * 0.62 * 0.9)


def filled(fmt, args):
    for a in args:
        fmt = fmt.replace("%s", a, 1)
    return fmt


class MoveGateText(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sections = monaudio.sections(util.slurp(PATCH, text=True))
        paths = [os.path.join(util.AOSP, rel) for rel in FONTS]
        cls.chain = [Font(p) for p in paths] if all(map(os.path.isfile, paths)) else None

    def texts(self, key):
        return [("en", key)] + sorted((lang, t) for lang, t in translations(self.sections, key).items() if t)

    def test_nano_says_them_in_every_language(self):
        said = literals(monaudio.added(self.sections[REL_SDMOVE])) + literals(monaudio.added(self.sections[REL_SYSTEM]))
        conv = re.compile(r"%(?:[0-9]+\$)?[sd]")
        for key in MOVE_NOTES + MOVE_OFFER + (CARD_WAIT,):
            self.assertIn(key, said)
            found = translations(self.sections, key)
            self.assertEqual(len(found), 21, key)
            for lang, text in found.items():
                self.assertTrue(text and text.strip(), f"{lang}: {key!r} is not translated")
                self.assertNotEqual(text, key, f"{lang}: {key!r} is English")
                self.assertEqual(conv.findall(text), conv.findall(key), (lang, key))
                self.assertEqual(text.count("%"), key.count("%"), (lang, key))

    def test_they_fit(self):
        """The modal's lines fit its panel, the offer's two lines and the card toast fit the message
        box, at 640x480, 720x720, 1280x720 and 480x640."""
        if self.chain is None:
            self.skipTest("the device fonts aren't in the AOSP tree ($AOSP)")
        bad = []
        for w, h in SCREENS + (PORTRAIT,):
            g = modal_geometry(w, h)
            for key in MOVE_NOTES:
                for lang, text in self.texts(key):
                    px = width(self.chain, filled(text, MOVE_FILL.get(key, ())), g["em"])
                    if px > g["room"]:
                        bad.append(f"{lang} {w}x{h} {text!r}: {px} px of {g['room']:.0f}")
            m = message_geometry(w, h)
            for key, em in ((MOVE_OFFER[0], "em1"), (MOVE_OFFER[1], "em2"), (CARD_WAIT, "em1")):
                for lang, text in self.texts(key):
                    px = width(self.chain, filled(text, MOVE_FILL.get(key, ())), m[em])
                    if px > m["room"]:
                        bad.append(f"{lang} {w}x{h} {text!r}: {px} px of {m['room']:.0f}")
        self.maxDiff = None
        self.assertEqual(bad, [])
