"""The first settings of Flycast and PPSSPP (mods/emulator-settings), and the one-time correction of the
Dreamcast clock GammaOS's file set (mods/hotkeys/flycast.json)."""
import configparser
import json
import re

from tests import util

OURS = f"{util.MODS}/emulator-settings"


def ini(path):
    c = configparser.ConfigParser(strict=True, interpolation=None)
    c.optionxform = str
    c.read_string(util.slurp(path, text=True))
    return c


class EmulatorSettings(util.TestCase):
    def test_flycast(self):
        cfg = ini(f"{OURS}/flycast/emu.cfg")
        self.assertEqual(cfg["config"]["Sh4Clock"], "200")   # MHz, the console's own
        self.assertEqual(cfg["config"]["PerGameVmu"], "no")   # the saves older installs have on their cards
        # The home folder Nano takes for Flycast's when it has not been moved.
        home = re.search(r'kFlycastDefHome\[\] = "([^"]+)"|kFlycastDefHome = "([^"]+)"',
                         util.slurp(f"{util.ROOT}/nano/NanoAppFiles.h", text=True))
        self.assertTrue(home)
        prefs = util.slurp(f"{OURS}/flycast/com.flycast.emulator_preferences.xml", text=True)
        self.assertIn(f'<string name="home_directory">{(home[1] or home[2]).rstrip("/")}/</string>', prefs)

    def test_ppsspp(self):
        cfg = ini(f"{OURS}/ppsspp/ppsspp.ini")
        self.assertEqual(cfg["Control"]["ShowTouchControls"], "False")
        # The same for every console would keep two of them from playing together.
        self.assertNotIn("MacAddress", util.slurp(f"{OURS}/ppsspp/ppsspp.ini", text=True))
        keys = ini(f"{OURS}/ppsspp/controls.ini")["ControlMapping"]
        self.assertEqual([keys[k] for k in ("Cross", "Circle", "Square", "Triangle")], ["10-96", "10-97", "10-99", "10-100"])
        # The triggers are axes only (xbox_triggers_plan.md).
        self.assertFalse({"10-104", "10-105"} & {t for v in keys.values() for t in v.split(",")})

    def test_an_older_installs_clock_is_corrected_once(self):
        rule, = [r for r in json.loads(util.slurp(f"{util.MODS}/hotkeys/flycast.json"))["provision"]
                 if "Sh4Clock" in r.get("values", {})]
        self.assertEqual(rule, {
            "file": "${flycast}/emu.cfg", "format": "ini", "section": "config", "mode": "once", "always": True,
            # Only GammaOS's value: a clock the user chose stays.
            "requires": {"file": "${flycast}/emu.cfg", "line": "Sh4Clock = 100"}, "values": {"Sh4Clock": "200"}})
