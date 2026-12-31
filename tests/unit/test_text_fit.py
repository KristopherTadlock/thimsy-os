"""Controller Bindings' texts fit Nano's screens (TODO.md, Controller Bindings explanation). Its
description (naming the hotkey combo chosen, or the one for Hotkey Combo Off) and Hotkey Combo's
(hotkey_combo_plan.md 2.1) wrap into 4 lines at 640x480, 720x720 and 1280x720, and into the line cap
at 480x640, in every language with the widest function button name and combo, no line wider than the
box. The toast "Games get <the combo>" fits the XMB clock bar without scrolling. So do dual screen mode's Switch Screen Button description and its notice
"Swap Screens comes later" (dual_screen_43_plan.md 4.3), and Output Resolution's description, its
"(native)" entry and its Auto row (auto_native_resolution_plan.md; the choices in the PS3 side panel).
And the dock notices (item docknotice, NanoMenuMtp.cpp's renderDockNotice) fit the centred message box
on one line each, in every language, with the line that says how to close them (item docknotice2). So does External Display's Main Screen
(item dualscreen2): their descriptions in 4 lines, their choices in the side panel, and what Nano says
about the main screen in the message box. So do Move to Other Screen's messages (dual_screen_43_plan.md
section 6), one line each in the message box.

The translations are the ones in nano/ps3xmb/i18n. The fonts are the image's: from the AOSP tree, or
Rodin from the composed Nano base (work/nano-composed) and the others where scripts/ci_fonts.sh puts them
(work/test-fonts), as on GitHub. There Chinese, Japanese and Korean are measured by the width every one of
their letters has in Noto Sans CJK. A test skips without the fonts; with THIMSY_NEED_FONTS=1 it fails.

Uses Nano's own wrap (nano/NanoTextWrap.cpp, built with g++ beside tests/fixtures/nano_textwrap/fit.cpp),
and widths as measureText's: each advance rounded to whole pixels at the raster size, which is what
FreeType's light hinting gives. The geometry is layoutCompute's (NanoMenuPS3Layout.cpp), drawDesc's and
drawPhotoBanner's at the default menu zoom 1.12 and Font Size 1.0. Arabic is measured by its base letters,
unshaped: a close stand-in.
"""
import atexit
import functools
import importlib.util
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

NANO = "frameworks/base/cmds/gammaos-nano"
REL_MENU = NANO + "/NanoMenuPS3Menu.cpp"
I18N = os.path.join(util.ROOT, "nano", "ps3xmb", "i18n")
DRIVER = os.path.join(util.TESTS, "fixtures", "nano_textwrap", "fit.cpp")
DEVICE_KEYS = os.path.join(util.MODS, "device-keys.json")
# Nano's face chain (openFontFaces), in the AOSP tree.
FONTS = (NANO + "/ps3xmb/fonts/ps3-rodin-regular.ttf",
         "external/roboto-fonts/Roboto-Regular.ttf",
         "external/noto-fonts/notosanscjk/NotoSansCJK-Regular.ttc",
         "external/noto-fonts/notonaskharabic/NotoNaskhArabic-Regular.ttf",
         "external/noto-fonts/notosansthai/NotoSansThai-Regular.ttf",
         "external/noto-fonts/notosanshebrew/NotoSansHebrew-Regular.ttf")
RODIN, CJK = FONTS[0], FONTS[2]

# comboText: %1$s the function button, %2$s the hotkey combo; the Off variant names the button only.
DESC = ("Off until restart: games get %2$s. Shortcuts, hold to quit, browser controls, mouse mode stop. "
        "%1$s opens this menu.")
DESC_OFF = "Off until restart: browser controls and mouse mode stop. %s opens this menu."
HOTKEYS = ("In a game, the two buttons chosen here work like %s for hotkeys; holding them 3 s quits. "
           "Off by default.")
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
# a choice wider than its room is drawn smaller, but never under 0.6 of full size. A 768p TV's own mode is
# no entry's: Linux's Auto runs it, and after a crash it is a "(native)" choice (monmode::skippedNative).
AT, HZ = "%s at %s", "%s Hz"
AUTO_RATE_PICKS = (("2560 x 1440", "50"), ("1920 x 1080", "50"), ("1366 x 768", "59.79"))
CHOICE_FLOOR = 0.6
NEAR_FULL = 0.98   # nobody sees this much (the Greek "4K60 (4:2:0) (native)" is 1 px too wide at 640x480)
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
       "Games get Start + Select",
       # retired as Hotkey Combo became Off by default (CU-COMBO-DEFAULT)
       "In a game, the buttons shown work like %s for hotkeys; holding them 3 s quits. If a game needs "
       "them, choose another or Off.")
# External Display's Main Screen (item dualscreen2, NanoMenuMonitorMode.cpp; its Controller Focus is gone): the
# descriptions, the choices of both side panels, and the messages (showXmbMessage, one line each; the
# refusals are in NanoScreenChoice.h's mainRefusalMessage).
REL_CHOICE = NANO + "/NanoScreenChoice.h"
MAIN_DESC = ("The screen for games, the home and the controller in Dual Screen. The built-in screen shows for "
             "15 s; choose Keep to keep it.")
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
CONVERSION = re.compile(r"%(?:[0-9]+\$)?[sd]")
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


class CjkWidths:
    """Noto Sans CJK's advances without the file: 1 em for a Chinese character, kana or full-width
    sign, 0.92 em for a Korean syllable."""
    upem = 1000

    class Letters:
        def __contains__(self, cp):
            return any(a <= cp <= b for a, b in ((0x2E80, 0x9FFF), (0xAC00, 0xD7A3), (0xF900, 0xFAFF),
                                                 (0xFF01, 0xFF60), (0xFFE0, 0xFFE6)))

    cmap = Letters()

    def advance(self, cp):
        return 920 if 0xAC00 <= cp <= 0xD7A3 else 1000


def font_file(rel):
    """The font Nano has as REL: the AOSP tree's, or the copy a GitHub run has of it. None without one."""
    near = (os.path.join(util.ROOT, "work", "nano-composed", rel[len(NANO) + 1:]) if rel == RODIN else
            os.path.join(util.ROOT, "work", "test-fonts", os.path.basename(rel)))
    return next((p for p in (os.path.join(util.AOSP, rel), near) if os.path.isfile(p)), None)


@functools.lru_cache(maxsize=None)
def face_chain():
    """(the faces in Nano's order, the fonts that are missing)."""
    files = {rel: font_file(rel) for rel in FONTS}
    faces = [Font(files[rel]) if files[rel] else CjkWidths() for rel in FONTS if files[rel] or rel == CJK]
    return faces, [rel for rel in FONTS if not files[rel] and rel != CJK]


def advance_px(chain, cp, px):
    """measureText's advance of CP at raster size PX: the first face that has it, else '?'."""
    face = next((f for f in chain if cp in f.cmap), None)
    if face is None:
        face, cp = chain[0], ord("?")
    return math.floor(face.advance(cp) * px / face.upem + 0.5)


def raster(em):
    return max(6, min(128, int(math.floor(em + 0.5))))   # nanoglyph::rasterPx, kMonoRasterMax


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


def title_geometry(w, h):
    """renderPs3Dialog's title on a page of its own: its em and its room, without the menu zoom."""
    d, s = min(w, h), layout(w, h)["s"] / UI_ZOOM
    boost = 1.0 if d >= 700 else 1.3 if d <= 480 else 1 + (700.0 - d) / 220.0 * 0.3
    return dict(em=s * 28.0 * boost, maxW=w - s * 200.0)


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


@functools.lru_cache(maxsize=None)
def language_files():
    """{language: its file's strings} of nano/ps3xmb/i18n."""
    out = {}
    for name in sorted(os.listdir(I18N)):
        if name.endswith(".json"):
            with open(os.path.join(I18N, name), encoding="utf-8") as f:
                out[name[:-5]] = json.load(f)
    return out


def translations(key):
    """{language: its translation of KEY, None without one}."""
    return {lang: strings.get(key) for lang, strings in language_files().items()}


class TextCase(util.TestCase):
    """What the classes below share: the patch, the fonts, a text in every language."""

    @classmethod
    def setUpClass(cls):
        cls.sections = monaudio.sections(util.thimsy_patch(text=True))

    @property
    def chain(self):
        """Nano's fonts; the test skips without them, or fails with THIMSY_NEED_FONTS=1."""
        faces, missing = face_chain()
        if missing:
            said = "no " + ", ".join(map(os.path.basename, missing)) + " in the AOSP tree ($AOSP) or under work/"
            if os.environ.get("THIMSY_NEED_FONTS") == "1":
                self.fail(said)
            self.skipTest(said)
        return faces

    def texts(self, key):
        """(language, text) for English and every language."""
        out = [("en", key)]
        for lang, text in translations(key).items():
            self.assertTrue(text, f"{lang}: {key!r} is not translated")
            out.append((lang, text))
        return out

    def assertTranslated(self, key, same_ok=False):
        """Every language has KEY, with its conversions (in their order, unless they are numbered), and not in
        English."""
        order = sorted if "$" in key else list
        found = translations(key)
        self.assertEqual(len(found), 21, key)
        for lang, text in found.items():
            self.assertTrue(text and text.strip(), f"{lang}: {key!r} is not translated")
            if not same_ok:
                self.assertNotEqual(text, key, f"{lang}: {key!r} is English")
            self.assertEqual(order(CONVERSION.findall(text)), order(CONVERSION.findall(key)), (lang, key))
            self.assertEqual(text.count("%"), key.count("%"), (lang, key))

    def too_wide(self, cases, em, room):
        """What of CASES, (language, text), is wider than ROOM at EM."""
        chain, out = self.chain, []
        for lang, text in cases:
            px = width(chain, text, em)
            if px > room:
                out.append(f"{lang} {text!r}: {px} px of {room:.0f}")
        return out


    def wide_choices(self, cases, floor=NEAR_FULL):
        """What of CASES is wider than the side panel's chooser has room for when drawn at FLOOR of its
        size, at 640x480, 720x720 and 1280x720."""
        bad = []
        for w, h in SCREENS:
            g = side_panel_geometry(w, h)
            bad += [f"{w}x{h} {b}" for b in self.too_wide(cases, g["em"], g["room"] / floor)]
        return bad

    def wide_messages(self, lines, fillings={}):
        """What of LINES, (key, "em1" or "em2"), is wider than the message box in some language, at 640x480,
        720x720, 1280x720 and 480x640."""
        bad = []
        lines = [([(lang, filled(t, fillings.get(key, ()))) for lang, t in self.texts(key)], em) for key, em in lines]
        for w, h in SCREENS + (PORTRAIT,):
            g = message_geometry(w, h)
            for cases, em in lines:
                bad += [f"{w}x{h} {b}" for b in self.too_wide(cases, g[em], g["room"])]
        return bad

    def wrapped(self, texts, w, h, g):
        """Nano's wrap of TEXTS (no line break in them) in G (maxW, em; for the line cap y0, lineH, descent):
        for each [lines needed, line cap, lines shown, widest shown line]."""
        chain, exe = self.chain, wrap_driver(self)
        px = raster(g["em"])
        cps = sorted({ord(c) for t in texts for c in t} | {ord("."), ord(" ")})
        lines = [str(len(cps))] + [f"{cp} {advance_px(chain, cp, px)}" for cp in cps]
        geo = f"{g['maxW']:.3f} {h} {g.get('y0', 0):.3f} {g.get('lineH', 1):.3f} {g.get('descent', 0):.3f}"
        lines += [f"{geo}\t{text}" for text in texts]
        path = os.path.join(os.path.dirname(exe), "cases.txt")
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(lines) + "\n")
        out = [row.split() for row in self.assertOk(util.run([exe, path])).stdout.splitlines()]
        self.assertEqual(len(out), len(texts))
        return out


_DRIVER_EXE = []


def wrap_driver(case):
    """The program that wraps with Nano's own code, built once a run."""
    if not _DRIVER_EXE:
        gxx = shutil.which("g++")
        if not gxx:
            case.skipTest("g++ isn't on PATH")
        work = tempfile.mkdtemp(prefix="thimsy-textfit-")
        atexit.register(util.rmtree, work)
        for name in ("NanoTextWrap.h", "NanoTextWrap.cpp"):
            shutil.copy(os.path.join(util.ROOT, "nano", name), work)
        exe = os.path.join(work, "fit")
        case.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", work, DRIVER,
                                os.path.join(work, "NanoTextWrap.cpp"), "-o", exe], timeout=300))
        _DRIVER_EXE.append(exe)
    return _DRIVER_EXE[0]


# The descriptions that 480x640 has no room for in every language.
LONG_IN_PORTRAIT = ("Where scraped box art and background art are stored.", "Moves your emulators' settings, saves",
                    "Keeps your emulators' settings, button maps", "Custom / ES-DE theme only: the folder")


def i18n_check():
    """Nano's own check of its translations, for the settings rows' texts."""
    path = os.path.join(util.ROOT, "nano", "test", "i18n_check.py")
    spec = importlib.util.spec_from_file_location("i18n_check_text_fit", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class Languages(TextCase):
    def test_each_is_measured(self):
        """The faces have every letter of every language: one they lack is measured as "?"."""
        chain, lacking = self.chain, {}
        for lang, strings in language_files().items():
            for c in sorted(set("".join(strings.values()))):
                if c.isalpha() and not any(ord(c) in f.cmap for f in chain):
                    lacking.setdefault(lang, []).append(c)
        self.assertEqual(lacking, {})


class Strings(TextCase):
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
        self.assertRegex(added, r"textwrap::descLineCap\(\(float\)mHeight, capY0,")

    def test_every_language_translates_them(self):
        for key in (DESC, DESC_OFF, HOTKEYS, TOAST, QUIT, SWAP_DESC, SWAP_TOAST, MON_DESC, AT):
            self.assertTranslated(key)
            for lang, text in translations(key).items():
                self.assertNotIn("Start + Select", text, (lang, key))
        for key in (NATIVE, AUTO, HZ):   # "Auto (%s)" and "%s Hz" are the same in many languages
            self.assertTranslated(key, same_ok=True)
        for key in OLD + (MON_DESC_OLD,):
            left = [lang for lang, text in translations(key).items() if text is not None]
            self.assertEqual(left, [], f"still there: {key[:30]!r}")

    def test_geometry_matches_the_measured_screens(self):
        """The model's numbers TODO.md gives: the 4th line ends at about y 294 at 640x480, and the
        description box is 321 px wide there, 376 px at 720x720 and 260 px at 480x640."""
        g = desc_geometry(640, 480)
        self.assertAlmostEqual(g["y0"] + 3 * g["lineH"] + 0.25 * g["em"], 294, delta=1.5)
        for (w, h), box in (((640, 480), 321), ((720, 720), 376), ((480, 640), 260)):
            self.assertAlmostEqual(desc_geometry(w, h)["maxW"], box, delta=1.5)
        self.assertAlmostEqual(toast_geometry(640, 480)["visible"], 244, delta=1.5)


class Fit(TextCase):
    def test_toast_fits_without_scrolling(self):
        bad = []
        for w, h in SCREENS + (PORTRAIT,):
            g = toast_geometry(w, h)
            texts = [(lang, fill(t, c)) for lang, t in self.texts(TOAST) for c in COMBOS] + self.texts(SWAP_TOAST)
            bad += [f"{w}x{h} {b}" for b in self.too_wide(texts, g["em"], g["visible"])]
        self.assertEqual(bad, [])

    def test_output_resolution_choices_fit(self):
        """Output Resolution's "(native)" entry, with any label that can carry it, and its Auto row,
        with what Auto picks, are drawn at full size in the side-panel chooser (not made visibly smaller
        to fit) at 640x480, 720x720 and 1280x720. Not at 480x640: its 150 px leave no room even for
        "Auto (1920 x 1080)" in English, so there the chooser draws every such row smaller."""
        texts = [(lang, fill(fmt, label)) for lang, fmt in self.texts(NATIVE) for label in NATIVE_LABELS]
        texts += [(lang, fill(fmt, label)) for lang, fmt in self.texts(AUTO) for label in AUTO_PICKS]
        self.assertEqual(self.wide_choices(texts), [])

    def test_output_resolution_rate_rows_fit(self):
        """The Auto row with a pick at another rate ("Auto (2560 x 1440 at 50 Hz)"), and a "(native)"
        choice at one, may be drawn smaller in the side-panel chooser, but stay above the renderer's
        floor, so they are never cut off, at 640x480, 720x720 and 1280x720. Not at 480x640, as test 42's
        "Auto (1920 x 1080 at 50 Hz)" already wasn't."""
        at, hz = dict(self.texts(AT)), dict(self.texts(HZ))
        rows = [(lang, fill(fmt, filled(at[lang], (size, hz[lang] % rate))))
                for lang, fmt in self.texts(AUTO) + self.texts(NATIVE) for size, rate in AUTO_RATE_PICKS]
        self.assertEqual(self.wide_choices(rows, CHOICE_FLOOR), [])

    def test_descriptions_fit(self):
        """In the lines the screen has room for, with every function button's name and every combo."""
        bad = []
        for w, h in SCREENS + (PORTRAIT,):
            g = desc_geometry(w, h)
            cases = []
            for key in (DESC, DESC_OFF, HOTKEYS, QUIT, SWAP_DESC, MON_DESC, MAIN_DESC, ARC_DESC, NEO_DESC):
                for lang, text in self.texts(key):
                    combos = COMBOS if "%2$s" in text else (None,)
                    fillings = {fill(text, n, c) for n in button_names() for c in combos}
                    cases += [(lang, key[:12], t) for t in sorted(fillings)]
            rows = self.wrapped([t for _l, _k, t in cases], w, h, g)
            for (lang, key, text), (needed, cap, _shown, widest) in zip(cases, rows):
                if int(needed) > int(cap) or float(widest) > g["maxW"]:
                    bad.append(f"{lang} {w}x{h} {key!r} {text!r}: {needed} lines of {cap}, widest {widest} of "
                               f"{g['maxW']:.0f} px")
        self.assertEqual(bad, [])

    def test_every_settings_description_is_shown_whole(self):
        """No description of the settings rows ends in "..." at 640x480, 720x720 and 1280x720, in any language.
        At 480x640 the longest four do in some, and no other."""
        check, name = i18n_check(), max(button_names(), key=len)
        source = check.stripped_source(os.path.join(util.ROOT, "nano"), check.DATA_TREE)
        keys = sorted({check.decode_c_literal(m.group(2)).decode("utf-8")
                       for m in check.DATA_ROW.finditer(source) if m.group(2)})
        self.assertGreater(len(keys), 200)
        cases = []
        for key in keys:
            texts = {"en": key, **{lang: strings.get(key, key) for lang, strings in language_files().items()}}
            cases += [(lang, key, text.replace("%1$s", name).replace("%s", name)) for lang, text in texts.items()]
        cut = {}
        for w, h in SCREENS + (PORTRAIT,):
            parts = [(n, line) for n, (_l, _k, text) in enumerate(cases) for line in text.split("\n")]
            needs = [0] * len(cases)
            for (n, _line), (lines, cap, _shown, _widest) in zip(
                    parts, self.wrapped([line for _n, line in parts], w, h, desc_geometry(w, h))):
                needs[n] += int(lines)
            for (lang, key, _text), needed in zip(cases, needs):
                if needed > int(cap):
                    cut.setdefault((w, h), {}).setdefault(key, []).append(f"{lang}: {needed} lines of {cap}")
        portrait = cut.pop(PORTRAIT, {})
        self.assertEqual(cut, {})
        self.assertEqual({k: v for k, v in portrait.items() if not k.startswith(LONG_IN_PORTRAIT)}, {})


def message_geometry(w, h):
    """renderLaunchBusyToast's box (showXmbMessage) and renderDockNotice's: each line's em and the room for
    the wider line, the box centred and no wider than the screen. The first wraps a longer line, the second
    does not."""
    sf = max(0.5, min(w / 1080.0, h / 720.0))
    return dict(em1=16 * 2.5 * sf, em2=16 * 1.5 * sf, room=w - 2 * 24.0 * sf)


class MainScreen(TextCase):
    """Main Screen (item dualscreen2): Nano uses the strings, every language
    translates them, and the choices and messages fit (the descriptions are in Fit)."""

    def test_nano_uses_them(self):
        monitor = literals(monaudio.added(self.sections[REL_MONMODE]))
        for key in (MAIN_DESC,) + MAIN_MESSAGES + MAIN_KEEP:
            self.assertIn(key, monitor)
        choice = literals(monaudio.added(self.sections[REL_CHOICE]))
        for key in MAIN_REFUSALS:
            self.assertIn(key, choice)

    def test_every_language_translates_them(self):
        for key in (MAIN_DESC,) + MAIN_MESSAGES + MAIN_REFUSALS + MAIN_KEEP:
            self.assertTranslated(key)
        for key in MAIN_CHOICES:
            self.assertTranslated(key, same_ok=key == "Monitor")   # the word in half of them

    def test_choices_fit_the_side_panel(self):
        """Both side panels' choices are drawn at full size at 640x480, 720x720 and 1280x720."""
        self.assertEqual(self.wide_choices([t for key in MAIN_CHOICES for t in self.texts(key)]), [])

    def test_messages_fit(self):
        """Each message fits the message box on one line at 640x480, 720x720, 1280x720 and 480x640 (a longer
        one would wrap)."""
        self.assertEqual(self.wide_messages((key, "em1") for key in sorted(set(MAIN_MESSAGES + MAIN_REFUSALS))), [])

    def test_page_titles_fit_two_lines(self):
        """The question whether to keep the main screen, and the longest title of such a page, end on the screen:
        renderPs3Dialog gives a title two lines before it cuts it (a file's name)."""
        with open(os.path.join(util.ROOT, "nano", "NanoMenuPS3Menu.cpp"), encoding="utf-8") as f:
            src = f.read()
        body = src[src.index("void NanoMenu::renderPs3Dialog() {"):]
        self.assertIn("wiztext::fitNamed(meas,", body[:body.index("// ---- body by type ----")])
        bad = []
        for w, h in SCREENS + (PORTRAIT,):
            g = title_geometry(w, h)
            cases = [t for key in (MAIN_KEEP[0], "This microSD Card Has Emulator Files") for t in self.texts(key)]
            for (lang, text), row in zip(cases, self.wrapped([t for _l, t in cases], w, h, g)):
                if int(row[0]) > 2:
                    bad.append(f"{lang} {w}x{h} {text!r}: {row[0]} lines")
        self.assertEqual(bad, [])


class MoveApp(TextCase):
    """Move to Other Screen: Nano uses the strings, every language translates them, and the
    messages fit the message box on one line."""

    def test_nano_uses_them(self):
        header = literals(arrangement.new_file(util.thimsy_patch(text=True), REL_MOVEAPP))
        for key in MOVE_MESSAGES:
            self.assertIn(key, header)
        self.assertIn(MOVE_ROW, literals(monaudio.added(self.sections[REL_MENU])))

    def test_every_language_translates_them(self):
        for key in MOVE_MESSAGES + (MOVE_ROW,):
            self.assertTranslated(key)

    def test_messages_fit(self):
        """Each message fits the message box on one line at 640x480, 720x720, 1280x720 and 480x640."""
        self.assertEqual(self.wide_messages((key, "em1") for key in MOVE_MESSAGES), [])


class ArcadeSettings(TextCase):
    """Game Options > Arcade Layout and Gamepad Settings > Neo Geo Layout (phase 5): Nano uses the
    strings, every language translates them, the choices fit the side panel and the message box (the
    descriptions are in Fit)."""

    def test_nano_uses_them(self):
        menu = literals(monaudio.added(self.sections[REL_MENU]))
        for key in (ARC_DESC, NEO_DESC) + ARC_LABELS:
            self.assertIn(key, menu)
        self.assertIn("mini:NEOGEO mini,classic:Classic", menu)
        remap = arrangement.new_file(util.thimsy_patch(text=True), NANO + "/NanoArcadeRemap.cpp")
        for key in ("Auto", "Core default", "Fight pad"):
            self.assertIn('"%s"' % key, remap)

    def test_every_language_translates_them(self):
        for key in (ARC_DESC, NEO_DESC) + ARC_LABELS + ARC_CHOICES_NEW + ARC_CHOICES_OLD:
            self.assertTranslated(key, same_ok=key in ("NEOGEO mini", "Auto"))   # SNK's product name

    def test_choices_fit_the_side_panel(self):
        """The choices are drawn at full size at 640x480, 720x720 and 1280x720."""
        choices = ARC_CHOICES_NEW + ARC_CHOICES_OLD
        self.assertEqual(self.wide_choices([t for key in choices for t in self.texts(key)]), [])

    def test_message_fits(self):
        """Choosing an Arcade Layout shows its name under "Arcade Layout", each on one line."""
        self.assertEqual(self.wide_messages((("Arcade Layout", "em1"), ("Core default", "em2"),
                                             ("Fight pad", "em2"))), [])


class DockNotice(TextCase):
    def test_nano_shows_them_translated(self):
        added = literals(monaudio.added(self.sections[REL_MTP]))
        for key in DOCK_NOTICES[0] + DOCK_NOTICES[1] + (DOCK_HINT,):
            self.assertIn(key, added)
            self.assertTranslated(key)

    def test_they_fit(self):
        """Each line fits the box at 640x480, 720x720, 1280x720 and 480x640: these are not wrapped."""
        lines = [(key, em) for pair in DOCK_NOTICES for key, em in zip(pair, ("em1", "em2"))]
        self.assertEqual(self.wide_messages(lines + [(DOCK_HINT, "em2")]), [])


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


class MoveGateText(TextCase):
    def test_nano_says_them_in_every_language(self):
        said = literals(monaudio.added(self.sections[REL_SDMOVE])) + literals(monaudio.added(self.sections[REL_SYSTEM]))
        for key in MOVE_NOTES + MOVE_OFFER + (CARD_WAIT,):
            self.assertIn(key, said)
            self.assertTranslated(key)

    def test_they_fit(self):
        """The modal's lines fit its panel, the offer's two lines and the card toast fit the message
        box, at 640x480, 720x720, 1280x720 and 480x640."""
        bad = []
        for w, h in SCREENS + (PORTRAIT,):
            g = modal_geometry(w, h)
            for key in MOVE_NOTES:
                cases = [(lang, filled(text, MOVE_FILL.get(key, ()))) for lang, text in self.texts(key)]
                bad += [f"{w}x{h} {b}" for b in self.too_wide(cases, g["em"], g["room"])]
        bad += self.wide_messages(((MOVE_OFFER[0], "em1"), (MOVE_OFFER[1], "em2"), (CARD_WAIT, "em1")), MOVE_FILL)
        self.maxDiff = None
        self.assertEqual(bad, [])


# The copy and scrape modal's texts of any length (NanoMenuScraper.cpp's renderScrapeProgress): its titles,
# what it says at the end (%d: up to five digits), and why it stopped.
MODAL_TITLES = ("Boxart Scraper", "Boxart Folder", "ES-DE Media Folder", "Move ES-DE to microSD",
                "Move Emulator Files to microSD", "Overwrite on SD Card")
MODAL_ENDS = ("Done. %d copied, %d already there, %d failed.", "Done. %d files moved, %d failed.",
              "Cancelled. %d with art, %d not found.", "All games are up to date.",
              "Done. %d updated, %d up to date, %d not found.", "Done. %d games with art, %d not found.")
MODAL_REASONS = ("This build has no ScreenScraper developer credentials, and TheGamesDB needs an API key (Boxart "
                 "Scraper settings).",
                 "Boxart folder is not available. Insert the SD card or pick another folder.",
                 "All games already have art (enable Overwrite to refresh).", "The scrape stopped before it finished.")


class ScrapeModal(TextCase):
    """On the RG Cube the reason a scrape could not start ran off both sides of the screen in 13 languages.
    These texts now wrap in the panel, and get smaller when they are too high."""

    def test_nano_wraps_them(self):
        with open(os.path.join(util.ROOT, "nano", "NanoMenuScraper.cpp"), encoding="utf-8") as f:
            src = f.read()
        body = src[src.index("void NanoMenu::renderScrapeProgress() {"):]
        for key in MODAL_ENDS + MODAL_TITLES[:2]:
            self.assertIn(key, literals(body))
        for text in ("title", "err.c_str()", "line, py + ph * 0.50f"):
            self.assertNotIn(f"centered({text}", body)
        for call in ("wrapped(title, 0.18f, 0.04f, 0.29f, 1.7f * sf", "wrapped(err, 0.52f, 0.34f, 0.80f, 1.0f * sf",
                     "wrapped(s, 0.50f, 0.34f, saidBot, 1.15f * sf", "wrapped(err, 0.66f, 0.65f, 0.80f, 0.85f * sf",
                     "err.empty() ? 0.80f : 0.65f"):
            self.assertIn(call, body)

    def test_they_have_room(self):
        """At half their size at the latest (wrapTextToFit's floor here) each has room between what is over
        and under it, in every language."""
        bad = []
        for w, h in SCREENS + (PORTRAIT,):
            sf = max(0.5, min(w / 1080.0, h / 720.0))
            for keys, scale, room in ((MODAL_TITLES, 1.7, 0.25), (MODAL_ENDS, 1.15, 0.31), (MODAL_REASONS, 1.0, 0.46),
                                      (MODAL_REASONS, 0.85, 0.15)):
                em = 16 * scale * sf * 0.5
                cases = [(lang, t.replace("%d", "88888")) for key in keys for lang, t in self.texts(key)]
                rows = self.wrapped([t for _l, t in cases], w, h, dict(maxW=w * 0.62 * 0.9, em=em))
                for (lang, text), row in zip(cases, rows):
                    if int(row[0]) * em * 1.2 > h * 0.3 * room:
                        bad.append(f"{lang} {w}x{h} {text!r}: {row[0]} lines")
        self.assertEqual(bad, [])


class SetupPages(TextCase):
    """The network and Bluetooth setup pages wrap and shrink their text (NanoWizText.h, its own test
    NanoWizText_test.cpp). Their real texts, on the page with the least room."""

    def test_no_text_is_too_long_for_its_page(self):
        """The DSi theme's page, 224 x 101 of its units over the Yes and No buttons, at the largest Font Size
        (1.30): fitBlock's last step, 0.55 of the size with lines 1.1 letters apart, has room for every body."""
        with open(os.path.join(util.ROOT, "nano", "NanoMenuPS3Menu.cpp"), encoding="utf-8") as f:
            src = f.read()
        start = src.index("static void wizDesc(")
        desc = src[start:src.index("\n} // namespace", start)]
        bodies = {t for m in re.findall(r"d\.body\s*=(.*?);", desc, re.S) for t in literals(m)}
        self.assertIn("Do you want to perform advanced settings?", bodies)
        scale = 480 / 192.0
        em = 12 * 1.30 * 0.55 * scale
        cases = [(lang, t) for key in sorted(bodies) for lang, t in self.texts(key.replace("\\n", "\n"))]
        parts = [(i, part) for i, (_l, t) in enumerate(cases) for part in t.split("\n")]
        rows = self.wrapped([part for _i, part in parts], 640, 480, dict(maxW=224 * scale, em=em))
        lines = [0] * len(cases)
        for (i, _part), row in zip(parts, rows):
            lines[i] += int(row[0])
        self.assertEqual([f"{lang} {t!r}: {n} lines" for (lang, t), n in zip(cases, lines)
                          if n * em * 1.1 > 101 * scale], [])


class CpuQuickMenu(TextCase):
    """The CPU Quick Menu (NanoRescueCore.cpp), drawn when the overlay cannot: its title, rows and dialog titles
    are one line each, cut at the edge when too long, and a dialog's body is kDialogBodyLinesMost lines at most."""

    def keys(self):
        """NanoRescueMenu.h's and NanoCloseLabel.h's texts: (one line in the menu, a dialog's title, its body)."""
        text = "".join(util.slurp(os.path.join(util.ROOT, "nano", name), text=True)
                       for name in ("NanoRescueMenu.h", "NanoCloseLabel.h"))
        menu = ("Quick Menu", "Resume", "Restart", "Power Off", "Close Game", "Close App")
        titles = ("Restart?", "Power Off?", "Close Game?", "Close App?")
        bodies = tuple(f"{what} Anything you haven't saved will be lost." for what in
                       ("The system will restart.", "The system will power off.", "%s will be closed."))
        for key in menu + titles + bodies + ("No", "Yes"):
            self.assertIn(f'"{key}"', text)
        return menu, titles, bodies

    def test_no_text_is_cut(self):
        core = util.slurp(os.path.join(util.ROOT, "nano", "NanoRescueCore.h"), text=True)
        most = int(re.search(r"kDialogBodyLinesMost = (\d+);", core).group(1))
        menu, titles, bodies = self.keys()
        every = lambda keys: [case for key in keys for case in self.texts(key)]
        bad = []
        for w, h in SCREENS + (PORTRAIT,):
            s = max(1, min(4, min(w, h) // 240))   # NanoCpuRaster.cpp: scaleFor, layoutAt, layoutDialog
            em, m = 13 * s, 8 * s                  # the font's pixels in a line of 16 * s (NanoRescueText.cpp)
            panel = min(w - 2 * m, 40 * 8 * s + 2 * m)
            box = panel - 2 * m
            bad += self.too_wide(every(menu), em, panel - 2 * m)
            bad += self.too_wide(every(titles), em, box - 2 * m)
            bad += self.too_wide(every(("No", "Yes")), em, min((box - 2 * m) // 2, 12 * 8 * s))
            cases = [(lang, t.replace("%s", "...")) for lang, t in every(bodies)]   # the name at its shortest
            rows = self.wrapped([t for _l, t in cases], w, h, dict(maxW=box - 2 * m, em=em))
            bad += [f"{lang} {w}x{h} {t!r}: {row[0]} lines" for (lang, t), row in zip(cases, rows)
                    if int(row[0]) > most]
        self.assertEqual(bad, [])
