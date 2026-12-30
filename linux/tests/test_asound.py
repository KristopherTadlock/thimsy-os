# SPDX-License-Identifier: MIT
"""The image's ALSA "default" (review finding linux-host-impls-3): /etc/alsa/conf.d/10-thimsy-default.conf
in the common overlay (CU-REG-BUILD; /etc/asound.conf until then) makes "default" plug over a dmix
on the card ALSA_CARD names, which thimsy-session puts in
Nano's environment, so Nano's streams and the game's share the card (the built-in card, or the HDMI
card by External Display > Audio Output). Parsed with a small reader
of alsa-lib's configuration syntax (no alsa-lib here)."""

import re
import unittest
from pathlib import Path
from typing import Any, Dict, List

LINUX = Path(__file__).resolve().parents[1]
ETC = LINUX / "board/common/rootfs-overlay/etc"
ASOUND = ETC / "asound.conf"
CONF_D = ETC / "alsa/conf.d"
DEFAULT = CONF_D / "10-thimsy-default.conf"
ROUTE = CONF_D / "20-route.conf"
SESSION = LINUX.parent / "rust/crates/thimsy-session/src"
NANO = LINUX.parent / "nano"


def tokens(text: str) -> List[str]:
    out = []
    for m in re.finditer(r'#[^\n]*|"((?:[^"\\]|\\.)*)"|([{}\[\]])|([^\s{}\[\]"#,;=]+)', text):
        if m.group(0).startswith("#"):
            continue
        out.append(m.group(1) if m.group(1) is not None else m.group(0))
    return out


def parse(toks: List[str], i: int = 0, end: str = "") -> Any:
    """A compound as a dict (dotted keys split), an array as a list."""
    if end == "]":
        arr = []
        while toks[i] != "]":
            v, i = value(toks, i)
            arr.append(v)
        return arr, i + 1
    d: Dict[str, Any] = {}
    while i < len(toks) and toks[i] != "}":
        key = toks[i]
        v, i = value(toks, i + 1)
        node = d
        parts = key.split(".")
        if parts[0] == "@args" and len(parts) > 1:
            # "@args [ CARD ]" lists the arguments; "@args.CARD { ... }" defines one.
            parts = ["@argdefs"] + parts[1:]
        for p in parts[:-1]:
            node = node.setdefault(p, {})
        node[parts[-1]] = v
    return d, i + 1


def value(toks: List[str], i: int) -> Any:
    if toks[i] == "{":
        return parse(toks, i + 1, "}")
    if toks[i] == "[":
        return parse(toks, i + 1, "]")
    return toks[i], i + 1


def merged_conf_d() -> Dict[str, Any]:
    """The conf.d files in alsa-lib's order (name order; versionsort and plain sorting agree for
    two-digit prefixes), a later file's '!' key replacing the same key without it."""
    merged: Dict[str, Any] = {}

    def merge(into: Dict[str, Any], new: Dict[str, Any]) -> None:
        for k, v in new.items():
            plain = k.lstrip("!")
            if k.startswith("!"):
                into.pop(plain, None)
                into[k] = v
            elif isinstance(v, dict) and isinstance(into.get(plain), dict):
                merge(into[plain], v)
            else:
                into[plain] = v

    for f in sorted(CONF_D.glob("*.conf")):
        merge(merged, parse(tokens(f.read_text(encoding="utf-8")))[0])
    return merged


class TestAsoundConf(unittest.TestCase):
    def setUp(self) -> None:
        self.conf, _ = parse(tokens(DEFAULT.read_text(encoding="utf-8")))

    def test_default_is_plug_over_a_dmix(self) -> None:
        pcm = self.conf["pcm"]
        self.assertEqual(pcm["!default"]["type"], "plug")
        slave = pcm["!default"]["slave"]["pcm"]
        self.assertEqual(slave, "thimsy_dmix")
        dmix = pcm[slave]
        self.assertEqual(dmix["type"], "dmix")
        self.assertEqual(dmix["ipc_perm"], "0666")  # Nano and the game share it
        self.assertEqual(dmix["slave"]["pcm"]["type"], "hw")

    def test_the_card_is_alsa_card(self) -> None:
        for card in (self.conf["pcm"]["thimsy_dmix"]["slave"]["pcm"]["card"],
                     self.conf["ctl"]["!default"]["card"]):
            self.assertEqual(card["@func"], "getenv")
            self.assertEqual(card["vars"], ["ALSA_CARD"])
            self.assertEqual(card["default"], "0")
        self.assertEqual(self.conf["ctl"]["!default"]["type"], "hw")

    def test_only_the_common_overlay_ships_one(self) -> None:
        found = sorted(str(p.relative_to(LINUX)) for p in LINUX.glob("board/**/asound.conf"))
        self.assertEqual(found, [str(ASOUND.relative_to(LINUX))])

    def test_asound_conf_defines_nothing(self) -> None:
        # alsa-lib's alsa.conf loads /etc/alsa/conf.d before /etc/asound.conf, so a definition in
        # asound.conf would win over every package's conf.d file (CU-REG-BUILD).
        self.assertEqual(tokens(ASOUND.read_text(encoding="utf-8")), [])

    def test_conf_d_files_are_named_for_their_order(self) -> None:
        names = sorted(p.name for p in CONF_D.iterdir() if p.is_file() and p.name != "README.md")
        self.assertIn(DEFAULT.name, names)
        for n in names:
            self.assertRegex(n, r"^[0-9][0-9]-[a-z0-9-]+\.conf$")
        # The image's own default is the first file: a package's later file overrides it.
        self.assertEqual(names[0], DEFAULT.name)

    def test_a_later_file_overrides_with_bang(self) -> None:
        merged = merged_conf_d()
        self.assertIn("!default", merged["pcm"])
        later = parse(tokens('pcm.!default { type plug slave.pcm "thimsy_route" }'))[0]
        self.assertEqual(later["pcm"]["!default"]["slave"]["pcm"], "thimsy_route")

    def test_the_session_gives_nano_the_card_and_nano_opens_default(self) -> None:
        session = (SESSION / "session/nano.rs").read_text(encoding="utf-8")
        # The built-in card, or the HDMI card by External Display > Audio Output (core/audio_route.rs),
        # set in Nano's environment unless a module has set one (CU-REG-SESSION-9).
        self.assertIn('const CARD: &str = "ALSA_CARD";', session)
        self.assertIn("let card = self.choose_audio_card();", session)
        self.assertRegex(session, r"if !env\.has\(CARD\) \{\s*env\.set\(CARD, &card\);")
        self.assertIn("env: self.nano_environment(),", session)
        alsa = (NANO / "platform/linux/AudioAlsa.cpp").read_text(encoding="utf-8")
        self.assertIn('kDevice = "default"', alsa)


class TestRouteConf(unittest.TestCase):
    """AUDIO-ROUTE (DECISIONS.md CU-AUDIO-ROUTE): 20-route.conf makes "default" plug -> thimsy_pre ->
    thimsy_out, which ends in the routing PCM (THIMSY_AUDIO_ROUTE=live) or the card's own dmix
    (launch, and when unset), each card's dmix with its own ipc_key."""

    def setUp(self) -> None:
        self.conf, _ = parse(tokens(ROUTE.read_text(encoding="utf-8")))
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

    def test_default_is_plug_over_thimsy_pre_on_the_card(self) -> None:
        d = self.pcm["!default"]
        self.assertEqual(d["type"], "plug")
        self.card_arg(d)
        self.assertEqual(self.refer(d), ["pcm.thimsy_pre:CARD=", "$CARD"])

    def test_thimsy_pre_is_a_pass_through_eq_can_override(self) -> None:
        pre = self.pcm["thimsy_pre"]
        self.assertEqual(pre["type"], "empty")
        self.card_arg(pre)
        self.assertEqual(self.refer(pre), ["pcm.thimsy_out:CARD=", "$CARD"])

    def test_thimsy_out_picks_its_end_by_the_route_mode(self) -> None:
        out = self.pcm["thimsy_out"]
        self.assertEqual(out["type"], "empty")
        self.card_arg(out)
        strings = self.refer(out)
        self.assertEqual(strings[0], "pcm.thimsy_out_")
        mode = strings[1]
        self.assertEqual(mode["@func"], "getenv")
        self.assertEqual(mode["vars"], ["THIMSY_AUDIO_ROUTE"])
        self.assertEqual(mode["default"], "launch")   # a program the session did not start
        self.assertEqual(strings[2:], [":CARD=", "$CARD"])
        for m in ("live", "launch"):
            self.assertIn("thimsy_out_" + m, self.pcm)

    def test_live_is_the_routing_pcm(self) -> None:
        live = self.pcm["thimsy_out_live"]
        self.card_arg(live)
        self.assertEqual(live["type"], "thimsy_route")
        self.assertEqual(live["card"], "$CARD")
        self.assertEqual(live["key"], "sys.thimsy.audio.card")
        self.assertEqual(live["slave_prefix"], "thimsy_card:CARD=")
        # What every card's dmix takes, so the plugin's stream fits each slave.
        dmix = self.pcm["thimsy_card"]["slave"]
        self.assertEqual((live["rate"], live["channels"], live["format"]),
                         (dmix["rate"], dmix["channels"], dmix["format"]))

    def test_launch_is_the_cards_dmix(self) -> None:
        launch = self.pcm["thimsy_out_launch"]
        self.assertEqual(launch["type"], "empty")
        self.card_arg(launch)
        self.assertEqual(self.refer(launch), ["pcm.thimsy_card:CARD=", "$CARD"])

    def test_each_card_has_its_own_dmix_key(self) -> None:
        card = self.pcm["thimsy_card"]
        self.card_arg(card)
        self.assertEqual(card["type"], "dmix")
        self.assertEqual(card["ipc_perm"], "0666")
        self.assertEqual(card["ipc_key_add_uid"], "false")
        self.assertEqual(card["slave"]["pcm"], {"type": "hw", "card": "$CARD", "device": "0"})
        ref = card["ipc_key"]
        self.assertEqual(ref["@func"], "refer")
        self.assertEqual(ref["name"]["strings"], ["thimsy.dmix_ipc_key.", "$CARD"])
        keys = self.conf["thimsy"]["dmix_ipc_key"]
        self.assertEqual(sorted(keys), [str(n) for n in range(8)])   # cards 0 to 7
        values = list(keys.values())
        self.assertEqual(len(set(values)), len(values))
        old = parse(tokens(DEFAULT.read_text(encoding="utf-8")))[0]["pcm"]["thimsy_dmix"]["ipc_key"]
        self.assertNotIn(old, values)
        # The old single dmix now names the card's own, so one card never has two.
        self.assertEqual(self.pcm["!thimsy_dmix"], {"type": "empty", "slave": {"pcm": "thimsy_card"}})

    def test_the_merged_conf_d_uses_the_route(self) -> None:
        merged = merged_conf_d()
        self.assertEqual(merged["pcm"]["!default"]["type"], "plug")
        self.assertEqual(self.refer(merged["pcm"]["!default"]), ["pcm.thimsy_pre:CARD=", "$CARD"])
        # The control stays 10-thimsy-default.conf's: the volume keys keep the built-in mixer.
        self.assertNotIn("ctl", self.conf)
        self.assertEqual(merged["ctl"]["!default"]["type"], "hw")

    def test_the_session_and_nano_name_the_same_key_and_variable(self) -> None:
        route = (SESSION / "core/audio_route.rs").read_text(encoding="utf-8")
        self.assertIn('pub const KEY_AUDIO_CARD: &str = "sys.thimsy.audio.card"', route)
        self.assertIn('pub const ENV_AUDIO_ROUTE: &str = "THIMSY_AUDIO_ROUTE"', route)
        self.assertIn("pub const MAX_ROUTE_CARD: i64 = 7;", route)
        self.assertIn('pub const ROUTE_PLUGIN_64: &str = "/usr/lib/alsa-lib/libasound_module_pcm_thimsy_route.so"', route)
        alsa = (NANO / "platform/linux/AudioAlsa.cpp").read_text(encoding="utf-8")
        self.assertIn('kCardKey = "sys.thimsy.audio.card"', alsa)
        self.assertIn('kRouteEnv = "THIMSY_AUDIO_ROUTE"', alsa)
        self.assertIn('std::string(kDevice) + ":CARD=" + card', alsa)
        core = (LINUX / "src/libthimsy-audioroute/src/route_core.h").read_text(encoding="utf-8")
        self.assertIn('#define TR_DEFAULT_KEY "sys.thimsy.audio.card"', core)
        self.assertIn("#define TR_CARD_MAX 7", core)
        self.assertIn('#define TR_DEFAULT_PREFIX "thimsy_card:CARD="', core)
        cmake = (LINUX / "src/libthimsy-audioroute/CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("${CMAKE_INSTALL_LIBDIR}/alsa-lib", cmake)
        # alsa-lib's global.h exports the plugin's version symbol only under PIC (review finding).
        self.assertIn("target_compile_definitions(asound_module_pcm_thimsy_route PRIVATE PIC)", cmake)
        make = (LINUX / "src/libthimsy-audioroute/Makefile").read_text(encoding="utf-8")
        self.assertIn("REL_FLAGS := -O2 -g -fPIC -DPIC ", make)
        self.assertIn("ASAN_FLAGS := -O0 -g -fPIC -DPIC ", make)


class TestBluetoothOutput(unittest.TestCase):
    """AUDIO-BT (DECISIONS.md CU-AUDIO-BT): 25-bluealsa.conf's two ends of the Bluetooth output, the
    loopback card D35bluetooth loads, and the names thimsy-btaudio and the session use."""

    BT = CONF_D / "25-bluealsa.conf"

    def setUp(self) -> None:
        self.pcm = parse(tokens(self.BT.read_text(encoding="utf-8")))[0]["pcm"]

    def test_the_capture_side_and_the_sink(self) -> None:
        cap = self.pcm["thimsy_bt_capture"]
        self.assertEqual((cap["type"], cap["card"], cap["device"], cap["subdevice"]), ("hw", "ThimsyBt", "1", "0"))
        sink = self.pcm["thimsy_bt"]
        self.assertEqual(sink["type"], "empty")
        self.assertEqual(sink["slave"]["pcm"], "bluealsa:DEV=00:00:00:00:00:00,PROFILE=a2dp")

    def test_default_is_left_alone(self) -> None:
        # The streams reach the loopback card through the session's card choice, not a new default.
        self.assertEqual(sorted(self.pcm), ["thimsy_bt", "thimsy_bt_capture"])
        merged = merged_conf_d()
        self.assertEqual(self.refer(merged["pcm"]["!default"]), ["pcm.thimsy_pre:CARD=", "$CARD"])

    def refer(self, node: Dict[str, Any]) -> List[str]:
        return node["slave"]["pcm"]["name"]["strings"]

    def test_the_names_agree(self) -> None:
        core = (LINUX / "src/libthimsy-audioroute/src/btaudio_core.h").read_text(encoding="utf-8")
        self.assertIn('#define TB_DEFAULT_CAPTURE "thimsy_bt_capture"', core)
        self.assertIn('#define TB_DEFAULT_SINK "thimsy_bt"', core)
        self.assertIn('#define TB_DEFAULT_KEY "sys.thimsy.audio.a2dp"', core)
        route = (SESSION / "core/audio_route.rs").read_text(encoding="utf-8")
        self.assertIn('pub const KEY_BT_AUDIO: &str = "sys.thimsy.audio.a2dp"', route)
        self.assertIn("pub const DEFAULT_BT_CARD: i64 = 7;", route)
        self.assertIn('pub const BT_CARD_ID: &str = "ThimsyBt"', route)
        self.assertIn('pub const BT_AUDIO_PID_FILE: &str = "/run/thimsy-btaudio.pid"', route)
        d35 = (ETC / "init.d/deferred/D35bluetooth").read_text(encoding="utf-8")
        self.assertIn('snd-aloop "index=$BT_CARD" id=ThimsyBt pcm_substreams=1', d35)
        self.assertIn("BT_CARD=7", d35)
        self.assertIn("BTAUDIO_PID=$R/run/thimsy-btaudio.pid", d35)
        self.assertIn("BTAUDIO_KEY=$R/run/thimsy/props/sys.thimsy.audio.a2dp", d35)


if __name__ == "__main__":
    unittest.main()
