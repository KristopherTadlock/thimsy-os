#!/usr/bin/env python3
# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""The golden vectors are what gen_golden.py writes, and the Python model keeps the rules the C++
side relies on (DECISIONS.md CU-EQ-7). Standard library only: python3 -B test_golden.py."""

from __future__ import annotations

import os
import re
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gen_golden as g  # noqa: E402

NANO = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "..", "nano")


class GoldenFile(unittest.TestCase):
    def test_the_file_is_up_to_date(self) -> None:
        with open(g.OUT, encoding="ascii", newline="") as f:
            self.assertEqual(f.read(), g.render(), "run python3 -B tests/gen_golden.py")

    def test_every_case_changes_the_sound(self) -> None:
        pcm = g.make_input()
        for name, props in g.CASES:
            out = g.chain(props, pcm)
            self.assertEqual(len(out), len(pcm), name)
            self.assertGreater(sum(1 for a, b in zip(pcm, out) if a != b), len(pcm) // 2, name)

    def test_the_change_is_heard_in_its_fade(self) -> None:
        pcm = g.make_input()
        for name, props, at, then in g.CHANGES:
            out = g.chain(props, pcm, g.RATE, at, then)
            stays = g.chain(props, pcm)
            self.assertEqual(out[:2 * at], stays[:2 * at], name)
            self.assertNotEqual(out[2 * at:], stays[2 * at:], name)

    def test_nothing_on_leaves_the_samples(self) -> None:
        pcm = g.make_input()
        self.assertEqual(g.chain({}, pcm), pcm)
        self.assertEqual(g.chain({"persist.sys.gammaeq.preamp_db": "0"}, pcm), pcm)


class LibcutilsRules(unittest.TestCase):
    def test_bool(self) -> None:
        p = g.Props({"a": "1", "b": "y", "c": "yes", "d": "on", "e": "true", "f": "0", "g": "n", "h": "no",
                     "i": "off", "j": "false", "k": "TRUE", "l": "2", "m": ""})
        for k in "abcde":
            self.assertTrue(p.bool(k, False), k)
        for k in "fghij":
            self.assertFalse(p.bool(k, True), k)
        for k in "klm":   # exact case; anything else and unset give the default
            self.assertTrue(p.bool(k, True), k)
            self.assertFalse(p.bool(k, False), k)

    def test_atof(self) -> None:
        self.assertEqual(g.atof(" 6"), 6.0)
        self.assertEqual(g.atof("0.3x"), 0.3)
        self.assertEqual(g.atof(".5"), 0.5)
        self.assertEqual(g.atof("2.5e3"), 2500.0)
        self.assertEqual(g.atof("1e"), 1.0)
        self.assertEqual(g.atof("abc"), 0.0)


class FollowsGammaEqDsp(unittest.TestCase):
    """The model names the keys and defaults nano/GammaEqDsp.h reads: a key or default changed there
    without this file following fails here."""

    def test_keys_and_defaults(self) -> None:
        with open(os.path.join(NANO, "GammaEqDsp.h"), encoding="utf-8") as f:
            dsp = f.read()
        found = set(re.findall(r'"(persist\.sys\.(?:spk|gammaeq)\.[a-z0-9_.]+)"', dsp))
        with open(g.__file__, encoding="utf-8") as f:
            model = f.read()
        for key in sorted(found):
            self.assertIn('"%s"' % key, model, key)
        self.assertEqual(len(found), 30)
        # Every number with its default and its range, as the model has them; the other four are the switches.
        number = r'%s\(%s\("(persist\.sys\.(?:spk|gammaeq)\.[a-z0-9_.]+)", (-?[0-9.]+)f?\), (-?[0-9.]+)f?, (-?[0-9.]+)f?\)'
        header = {m[0]: tuple(map(float, m[1:])) for m in re.findall(number % ("inRange", "propFloat"), dsp)}
        self.assertEqual(len(header), 26)
        self.assertEqual({m[0]: tuple(map(float, m[1:])) for m in re.findall(number % ("ranged", r"p\.float"), model)},
                         header)
        # The menu's slider has the same range.
        with open(os.path.join(NANO, "NanoMenuPS3Menu.cpp"), encoding="utf-8") as f:
            sliders = dict(re.findall(r'SettingSource::kProp, "(persist\.sys\.[a-z0-9_.]+)", "[^"]*", "slider:([-0-9.:]+)"',
                                      f.read()))
        for key, (_, low, high) in header.items():
            self.assertEqual(tuple(map(float, sliders[key].split(":")[:2])), (low, high), key)

    def test_the_plugin_follows_every_key_and_nano_supports_them(self) -> None:
        """EqWatch follows kEqKeys only (src/EqProps.cpp): every key GammaEqDsp.h reads is there, and
        its persist keys are the rows of nano/platform/linux/settings.d/eq.inc and the keys the
        Settings > EQ pages bind (NanoMenuPS3Menu.cpp)."""
        here = os.path.dirname(os.path.abspath(__file__))
        with open(os.path.join(NANO, "GammaEqDsp.h"), encoding="utf-8") as f:
            dsp = set(re.findall(r'"(persist\.sys\.(?:spk|gammaeq)\.[a-z0-9_.]+)"', f.read()))
        with open(os.path.join(here, "..", "src", "EqProps.cpp"), encoding="utf-8") as f:
            props = f.read()
        listed = re.findall(r'^\s+"([a-z0-9_.]+)",$', props.split("kEqKeys[] = {", 1)[1].split("};", 1)[0], re.M)
        self.assertEqual(len(listed), 34)
        self.assertEqual(len(set(listed)), 34)
        self.assertLessEqual(dsp, set(listed))
        with open(os.path.join(NANO, "platform", "linux", "settings.d", "eq.inc"), encoding="utf-8") as f:
            rows = re.findall(r'THIMSY_SETTING_IF\(SpeakerEq, Prop, "([a-z0-9_.]+)", "", AsIs\)', f.read())
        self.assertEqual(sorted(rows), sorted(listed))
        with open(os.path.join(NANO, "NanoMenuPS3Menu.cpp"), encoding="utf-8") as f:
            menu = set(re.findall(r'SettingSource::kProp, "(persist\.sys\.(?:spk|gammaeq)\.[a-z0-9_.]+)"', f.read()))
        # The menu has a row for each but the hidden force switch and the counter.
        self.assertEqual(set(listed) - menu, {"persist.sys.gammaeq.force", "persist.sys.spk.peq.seq"})
        self.assertLessEqual(menu, set(listed))


if __name__ == "__main__":
    unittest.main()
