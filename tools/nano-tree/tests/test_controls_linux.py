"""The controls contract between thimsy-padd and Nano on Linux (docs/linux/controls.md): the values each
side names on its own must agree, since neither is compiled against the other.

- the tap's pad and summon record types (padd's io/Control.h, Nano's platform/linux/InputPolicy.h);
- the phys prefix padd gives every device it makes (core/PadClass.h) and the one NanoAbxy.h accepts;
- the SDL mapping file padd writes (core/Mappings.h) and the one Nano's launcher points games at
  (platform/linux/Launcher.h);
- the settings Linux supports for padd (platform/linux/Settings.cpp's kPaddSettings) and the keys whose
  changes wake padd (io/Control.h's kWatchedKeys): padd must hear every one of them change;
- the tap key range NanoAbxy.h keys each player by stays clear of padd's player numbers' range.

Fork-only: it never gates an Android build. Run with

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_controls_linux.py
"""
from __future__ import annotations

import os
import re
import unittest

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
NANO = os.path.join(ROOT, "nano")
PADD = os.path.join(ROOT, "linux", "src", "thimsy-padd", "src")

CONTROL_H = os.path.join(PADD, "io", "Control.h")
PADCLASS_H = os.path.join(PADD, "core", "PadClass.h")
MAPPINGS_H = os.path.join(PADD, "core", "Mappings.h")
CHORDS_H = os.path.join(PADD, "core", "Chords.h")
INPUT_POLICY_H = os.path.join(NANO, "platform", "linux", "InputPolicy.h")
LAUNCHER_H = os.path.join(NANO, "platform", "linux", "Launcher.h")
SETTINGS_CPP = os.path.join(NANO, "platform", "linux", "Settings.cpp")
ABXY_H = os.path.join(NANO, "NanoAbxy.h")


def read(path):
    with open(path, "r", encoding="utf-8") as fh:
        return fh.read()


def constant(text, name):
    """The value of `constexpr <type> NAME = <value>;` (a number or a string literal)."""
    m = re.search(r"constexpr\s+(?:const\s+)?[\w:]+\s*\*?\s*" + re.escape(name) + r"\s*=\s*([^;]+);", text)
    if not m:
        raise AssertionError("no constant %s" % name)
    v = m.group(1).strip()
    if v.startswith('"'):
        return v.strip('"')
    return int(v, 0)


def table(text, name):
    """The string literals of `NAME[] = {...};`, in order."""
    m = re.search(re.escape(name) + r"\[\]\s*=\s*\{(.*?)\};", text, re.S)
    if not m:
        raise AssertionError("no table %s" % name)
    return re.findall(r'"([^"]*)"', m.group(1))


def watched(key, watched_keys):
    """Whether a change to KEY wakes padd: a watched key equal to it, or a prefix ending in '.'."""
    return any(key == w or (w.endswith(".") and key.startswith(w)) for w in watched_keys)


ALL = (CONTROL_H, PADCLASS_H, MAPPINGS_H, CHORDS_H, INPUT_POLICY_H, LAUNCHER_H, SETTINGS_CPP, ABXY_H)


@unittest.skipUnless(all(os.path.isfile(p) for p in ALL), "no thimsy-padd or Nano Linux sources here")
class ControlsContract(unittest.TestCase):
    def test_tap_records(self):
        padd, nano = read(CONTROL_H), read(INPUT_POLICY_H)
        for name in ("kTapPadRecord", "kTapSummonRecord"):
            self.assertEqual(constant(padd, name), constant(nano, name), name)
        self.assertEqual(constant(padd, "kTapPadRecord"), 0xF6)
        self.assertEqual(constant(padd, "kTapSummonRecord"), 0xF5)  # overlay.md 4.2
        # Both above EV_MAX (0x1f), so neither is ever a real event.
        self.assertGreater(constant(padd, "kTapSummonRecord"), 0x1F)
        self.assertEqual(constant(padd, "kDefaultTapPath"), constant(nano, "kDefaultTapPath"))
        self.assertEqual(constant(padd, "kInterceptKey"), constant(nano, "kInterceptKey"))

    def test_phys_prefix(self):
        prefix = constant(read(PADCLASS_H), "kPhysPrefix")
        self.assertEqual(prefix, "thimsy-padd/")
        abxy = read(ABXY_H)
        m = re.search(r'strncmp\(phys, "([^"]+)", (\d+)\)', abxy)
        self.assertIsNotNone(m, "NanoAbxy.h's isGammapadPad no longer accepts padd's phys prefix")
        self.assertEqual(m.group(1), prefix)
        self.assertEqual(int(m.group(2)), len(prefix))
        self.assertIn('strcmp(phys, "gammapad-virtual") == 0', abxy)  # Android's pad still counts

    def test_the_launcher_points_games_at_padds_mapping(self):
        m = read(MAPPINGS_H)
        path = constant(m, "kInputDir") + "/" + constant(m, "kSdlMappingFile")
        launcher = read(LAUNCHER_H)
        self.assertIn('"%s"' % path, launcher)
        for var in ("SDL_JOYSTICK_HIDAPI", "SDL_GAMECONTROLLER_USE_BUTTON_LABELS", "SDL_GAMECONTROLLERCONFIG_FILE"):
            self.assertIn(var, launcher)

    def test_padd_hears_every_setting_linux_supports_for_it(self):
        keys = table(read(SETTINGS_CPP), "kPaddSettings")
        self.assertGreaterEqual(len(keys), 10)
        watched_keys = table(read(CONTROL_H), "kWatchedKeys")
        unheard = [k for k in keys if not watched(k, watched_keys)]
        self.assertEqual(unheard, [], "settings padd would not notice changing")
        # The stage's pid gates the hotkey layer; padd must hear it too.
        stage = constant(read(CHORDS_H), "kStagePidKey")
        self.assertTrue(watched(stage, watched_keys), stage)

    def test_tap_keys_stay_clear_of_real_descriptors(self):
        abxy = read(ABXY_H)
        base = constant(abxy, "kTapKeyBase")
        # FdState's table has 1024 slots, keyed by fd % 1024; a tap key is base - player, players 1..63.
        self.assertLess(base, 1024)
        self.assertGreaterEqual(base - 63, 900)


class Helpers(unittest.TestCase):
    def test_constant_and_table(self):
        text = ('constexpr uint16_t kA = 0xF6;\nconstexpr const char* kB = "x/y";\n'
                'constexpr const char* kT[] = {\n    "a.", "b",\n};\n')
        self.assertEqual(constant(text, "kA"), 0xF6)
        self.assertEqual(constant(text, "kB"), "x/y")
        self.assertEqual(table(text, "kT"), ["a.", "b"])
        self.assertTrue(watched("a.b", ["a."]))
        self.assertFalse(watched("ab", ["a"]))


if __name__ == "__main__":
    unittest.main()
