#!/usr/bin/env python3
# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""/etc/alsa/conf.d/30-eq.conf (DECISIONS.md CU-EQ-6): it replaces AUDIO-ROUTE's thimsy_pre with a
choice between thimsy-eq's plugin and a plain pass-through, by THIMSY_AUDIO_EQ (plain when unset),
both keeping the CARD argument and playing into "thimsy_out:CARD=$CARD"; the plugin's fields are
the ones pcm_thimsyeq.cpp takes; the session's Jack module names the same variable, values and
plugin paths. Parsed with linux/tests/test_asound.py's reader (no alsa-lib here). Standard library
only: python3 -B test_eq_conf.py."""

from __future__ import annotations

import re
import sys
import unittest
from pathlib import Path
from typing import Any, Dict, List

HERE = Path(__file__).resolve().parent
EQ = HERE.parent
LINUX = EQ.parents[1]
sys.path.insert(0, str(LINUX / "tests"))
from test_asound import CONF_D, merged_conf_d, parse, tokens  # noqa: E402

CONF = CONF_D / "30-eq.conf"
JACK_RS = LINUX.parent / "rust/crates/thimsy-session/src/modules/jack.rs"
PLUGIN_CPP = EQ / "src/pcm_thimsyeq.cpp"


class TestEqConf(unittest.TestCase):
    def setUp(self) -> None:
        self.conf, _ = parse(tokens(CONF.read_text(encoding="utf-8")))
        self.pcm = self.conf["pcm"]

    def card_arg(self, node: Dict[str, Any]) -> None:
        self.assertEqual(node["@args"], ["CARD"])
        d = node["@argdefs"]["CARD"]
        self.assertEqual(d["type"], "string")
        self.assertEqual(d["default"]["@func"], "getenv")
        self.assertEqual(d["default"]["vars"], ["ALSA_CARD"])
        self.assertEqual(d["default"]["default"], "0")

    def refer(self, node: Dict[str, Any]) -> List[Any]:
        ref = node["slave"]["pcm"]
        self.assertEqual(ref["@func"], "refer")
        self.assertEqual(ref["name"]["@func"], "concat")
        return ref["name"]["strings"]

    def test_it_overrides_thimsy_pre_by_the_variable(self) -> None:
        self.assertNotIn("thimsy_pre", self.pcm)   # only the '!' form: it replaces 20-route.conf's
        pre = self.pcm["!thimsy_pre"]
        self.assertEqual(pre["type"], "empty")
        self.card_arg(pre)
        strings = self.refer(pre)
        self.assertEqual(strings[0], "pcm.thimsy_eq_")
        var = strings[1]
        self.assertEqual(var["@func"], "getenv")
        self.assertEqual(var["vars"], ["THIMSY_AUDIO_EQ"])
        self.assertEqual(var["default"], "plain")   # a program the session did not start
        self.assertEqual(strings[2:], [":CARD=", "$CARD"])

    def test_both_ends_play_into_thimsy_out_on_the_card(self) -> None:
        for name in ("thimsy_eq_plugin", "thimsy_eq_plain"):
            node = self.pcm[name]
            self.card_arg(node)
            self.assertEqual(self.refer(node), ["pcm.thimsy_out:CARD=", "$CARD"], name)
        self.assertEqual(self.pcm["thimsy_eq_plain"]["type"], "empty")
        plugin = self.pcm["thimsy_eq_plugin"]
        self.assertEqual(plugin["type"], "thimsyeq")
        self.assertEqual(plugin["card"], "$CARD")

    def test_the_plugin_takes_these_fields(self) -> None:
        src = PLUGIN_CPP.read_text(encoding="utf-8")
        self.assertIn("SND_PCM_PLUGIN_DEFINE_FUNC(thimsyeq)", src)
        for field in self.pcm["thimsy_eq_plugin"]:
            if field.startswith("@") or field in ("type", "slave"):
                continue
            self.assertIn('strcmp(id, "%s")' % field, src, field)

    def test_the_session_names_the_same_variable_and_plugin(self) -> None:
        jack = JACK_RS.read_text(encoding="utf-8")
        self.assertIn('pub const AUDIO_EQ_ENV: &str = "THIMSY_AUDIO_EQ"', jack)
        self.assertIn('pub const EQ_PLUGIN_64: &str = "/usr/lib/alsa-lib/libasound_module_pcm_thimsyeq.so"', jack)
        self.assertIn('pub const HEADPHONES_KEY: &str = "sys.thimsy.audio.headphones"', jack)
        end = re.search(r'fn eq_end\([^{]*\{.*? \{\s*"(\w+)"\s*\} else \{\s*"(\w+)"\s*\}\s*\}', jack, re.S)
        assert end
        self.assertEqual(end.groups(), ("plugin", "plain"))
        for value in end.groups():
            self.assertIn("thimsy_eq_" + value, self.pcm)

    def test_the_merged_conf_d_keeps_one_thimsy_pre(self) -> None:
        merged = merged_conf_d()["pcm"]
        self.assertIn("!thimsy_pre", merged)
        self.assertNotIn("thimsy_pre", merged)
        self.assertEqual(merged["!thimsy_pre"]["slave"]["pcm"]["name"]["strings"][0], "pcm.thimsy_eq_")

    def test_the_keys_are_the_plugins(self) -> None:
        props = (EQ / "src/EqProps.h").read_text(encoding="utf-8")
        for key in ("persist.sys.gammaeq.enable", "persist.sys.gammaeq.force", "persist.sys.gammaeq.spk_only",
                    "sys.thimsy.audio.card", "sys.thimsy.audio.headphones"):
            self.assertIn('"%s"' % key, props, key)
        self.assertIn("extern const char* const kEqKeys[];", props)


if __name__ == "__main__":
    unittest.main()
