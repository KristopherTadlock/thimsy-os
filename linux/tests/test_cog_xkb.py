# SPDX-License-Identifier: MIT
"""The browser's keyboard layout (linux/gpl/package/thimsy-cog/xkb, CU-APPS-TURN-4): every key
Thimsy Gamepad's browser mode sends has a place and a symbol, the package installs what is there,
and libxkbcommon, where the host has it, compiles it by the names libwpe asks for."""
import ctypes
import ctypes.util
import os
import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
PKG = ROOT / "linux/gpl/package/thimsy-cog"
XKB = PKG / "xkb"
BROWSER_MODE = ROOT / "linux/src/thimsy-padd/src/core/BrowserMode.cpp"

# linux/input-event-codes.h
CODES = {"KEY_TAB": 15, "KEY_W": 17, "KEY_R": 19, "KEY_T": 20, "KEY_ENTER": 28, "KEY_LEFTCTRL": 29,
         "KEY_L": 38, "KEY_LEFTSHIFT": 42, "KEY_B": 48, "KEY_M": 50, "KEY_UP": 103, "KEY_LEFT": 105,
         "KEY_RIGHT": 106, "KEY_DOWN": 108}
# Cog's own keys (patch 0001's browser_key_event): they never reach the page.
COGS = {"KEY_BACK", "KEY_F13"}


def keycodes():
    text = (XKB / "keycodes/evdev").read_text(encoding="utf-8")
    return dict((name, int(code)) for name, code in re.findall(r"<(\w+)>\s*= (\d+);", text))


class CogXkb(unittest.TestCase):
    def test_every_key_has_a_code_and_symbols(self):
        codes = keycodes()
        self.assertEqual(len(set(codes.values())), len(codes))
        text = (XKB / "symbols/us").read_text(encoding="utf-8")
        keys = re.findall(r"key <(\w+)> \{ type = \"(\w+)\", symbols\[Group1\] = \[ ([^\]]+) \] \};", text)
        self.assertEqual(sorted(k[0] for k in keys), sorted(codes))
        types = set(re.findall(r'type "(\w+)"', (XKB / "types/basic").read_text(encoding="utf-8")))
        for name, kind, symbols in keys:
            self.assertIn(kind, types, name)
            self.assertEqual(len(symbols.split(", ")), 1 if kind == "ONE_LEVEL" else 2, name)
        for name in re.findall(r"<(\w+)>", text[text.index("modifier_map"):]):
            self.assertIn(name, codes)

    def test_the_pads_keys_are_in_it(self):
        sent = set(re.findall(r"\bKEY_[A-Z0-9]+\b", BROWSER_MODE.read_text(encoding="utf-8")))
        self.assertIn("KEY_ENTER", sent)
        have = set(keycodes().values())
        for key in sorted(sent - COGS):
            self.assertIn(key, CODES, "a new key of the browser mode: add its code here and to xkb/")
            self.assertIn(CODES[key] + 8, have, key)

    def test_the_package_installs_all_of_it_where_the_start_looks(self):
        mk = (PKG / "thimsy-cog.mk").read_text(encoding="utf-8")
        listed = re.search(r"\$\(foreach f,([^,]+),", mk).group(1).split()
        self.assertEqual(sorted(listed), sorted(p.relative_to(XKB).as_posix() for p in XKB.rglob("*") if p.is_file()))
        self.assertIn("$(TARGET_DIR)/usr/share/thimsy/xkb/$(f)", mk)
        start = (PKG / "cog-start").read_text(encoding="utf-8")
        self.assertIn("XKB_CONFIG_ROOT=/usr/share/thimsy/xkb ", start)
        self.assertIn("XCOMPOSEFILE=/usr/share/thimsy/xkb/Compose\n", start)

    def test_libxkbcommon_compiles_it(self):
        path = os.environ.get("THIMSY_TEST_LIBXKBCOMMON") or ctypes.util.find_library("xkbcommon")
        if not path:
            self.skipTest("no libxkbcommon")
        lib = ctypes.CDLL(path)

        class Names(ctypes.Structure):
            _fields_ = [(n, ctypes.c_char_p) for n in ("rules", "model", "layout", "variant", "options")]

        for name in ("xkb_context_new", "xkb_keymap_new_from_names", "xkb_state_new"):
            getattr(lib, name).restype = ctypes.c_void_p
        context = ctypes.c_void_p(lib.xkb_context_new(1))  # no default includes: this folder only
        self.assertTrue(context.value)
        self.assertEqual(lib.xkb_context_include_path_append(context, os.fsencode(XKB)), 1)
        names = Names(b"evdev", b"pc105", b"us", b"", b"")  # libwpe's src/input-xkb.c
        keymap = ctypes.c_void_p(lib.xkb_keymap_new_from_names(context, ctypes.byref(names), 0))
        self.assertTrue(keymap.value)
        for mod in (b"Shift", b"Control", b"Mod1", b"Meta"):  # libwpe looks each up unchecked
            self.assertLess(lib.xkb_keymap_mod_get_index(keymap, mod), 32, mod)
            self.assertGreaterEqual(lib.xkb_keymap_mod_get_index(keymap, mod), 0, mod)
        state = ctypes.c_void_p(lib.xkb_state_new(keymap))

        def symbol(code):
            out = ctypes.create_string_buffer(64)
            lib.xkb_keysym_get_name(lib.xkb_state_key_get_one_sym(state, code + 8), out, 64)
            return out.value.decode()

        self.assertEqual([symbol(c) for c in (28, 103, 108, 105, 106, 30, 2)],
                         ["Return", "Up", "Down", "Left", "Right", "a", "1"])
        lib.xkb_state_update_key(state, 42 + 8, 1)
        self.assertEqual([symbol(c) for c in (30, 2, 53)], ["A", "exclam", "question"])
        lib.xkb_state_update_key(state, 42 + 8, 0)
        for code, after in ((58, ["A", "1"]), (58, ["a", "1"])):  # Caps Lock on, then off
            lib.xkb_state_update_key(state, code + 8, 1)
            lib.xkb_state_update_key(state, code + 8, 0)
            self.assertEqual([symbol(c) for c in (30, 2)], after)


if __name__ == "__main__":
    unittest.main()
