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
        session = (LINUX / "src/thimsy-session/src/Session.cpp").read_text(encoding="utf-8")
        # The built-in card, or the HDMI card by External Display > Audio Output (core/AudioRoute.h),
        # set in Nano's environment before the modules' contributions (CU-REG-SESSION-9).
        self.assertIn("const std::string card = chooseAudioCard();", session)
        self.assertIn('env.set("ALSA_CARD", card);', session)
        self.assertIn("s.env = nanoEnvironment();", session)
        alsa = (NANO / "platform/linux/AudioAlsa.cpp").read_text(encoding="utf-8")
        self.assertIn('kDevice = "default"', alsa)


if __name__ == "__main__":
    unittest.main()
