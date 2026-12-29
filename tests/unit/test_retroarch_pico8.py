"""RetroArch's image viewer is off, or a .p8.png game shows its picture instead of starting (CU-ARCD-18)."""

import json
import pathlib
import unittest

HOTKEYS = pathlib.Path(__file__).resolve().parents[2] / "mods" / "hotkeys"
KEY = "builtin_imageviewer_enable"


class RetroArchPico8(unittest.TestCase):
    def rules(self, name):
        rules = json.loads((HOTKEYS / name).read_text(encoding="utf-8"))["provision"]
        return [r for r in rules if KEY in r.get("values", {})]

    def test_an_existing_config_gets_it_once_on_both_systems(self):
        for name, file in (("retroarch.json", "${sdcard}/Android/data/com.retroarch.aarch64/files/retroarch.cfg"),
                           ("linux/retroarch.json", "/storage/.config/retroarch/retroarch.cfg")):
            with self.subTest(name):
                (rule,) = self.rules(name)
                self.assertEqual(rule["file"], file)
                self.assertEqual(rule["format"], "retroarch_cfg")
                # "once", not "onceIfDefault": that is a controller rule, skipped with Controller Enable off.
                self.assertEqual(rule["mode"], "once")
                self.assertIs(rule["always"], True)
                self.assertEqual(rule["values"][KEY], "false")

    def test_a_new_linux_config_has_it(self):
        text = (HOTKEYS / "linux" / "retroarch.json").read_text(encoding="utf-8")
        templates = [r["template"] for r in json.loads(text)["provision"]
                     if r["file"].endswith("/retroarch.cfg") and "template" in r]
        self.assertEqual(len(templates), 1)
        self.assertIn(KEY + ' = "false"\n', templates[0])


if __name__ == "__main__":
    unittest.main()
