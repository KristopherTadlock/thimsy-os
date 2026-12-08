"""RGB-LED: device.json's leds block (linux/schema/device.d/leds.schema.json), the fixtures for the
RG40XX H, RG40XX V and RG CubeXX (linux/tests/fixtures/leds/), and the importer's mapping of ROCKNIX's
stick-LED quirk and device-tree LED nodes (thimsy_import/leds.py). The golden import (test_golden)
pins what the RG40XX H's ROCKNIX facts give."""

from __future__ import annotations

import copy
import json
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _common as c  # noqa: E402
from thimsy_import import devicejson, leds  # noqa: E402

FIXTURES = c.LINUX / "tests" / "fixtures" / "leds"
RG40XXH_DTS = (c.FIXTURE / "projects/ROCKNIX/devices/H700/linux/dts/allwinner/"
               "sun50i-h700-anbernic-rg40xx-h.dts").read_text(encoding="utf-8")
QUIRK = {"DEVICE_ANALOG_STICKS_LED_CONTROL": "true"}

MULTICOLOR_DTS = """
/ {
    multi-led {
        compatible = "leds-group-multicolor";
        color = <LED_COLOR_ID_RGB>;
        function = LED_FUNCTION_INDICATOR;
        function-enumerator = <1>;
        leds = <&r0>, <&g0>, <&b0>;
    };
    rgb-right {
        compatible = "pwm-leds-multicolor";
        multi-led {
            label = "right-stick";
            color = <LED_COLOR_ID_MULTI>;  /* a label wins */
            led-red { color = <LED_COLOR_ID_RED>; pwms = <&pwm 0 25000 0>; };
        };
    };
    status-led {
        color = <LED_COLOR_ID_GREEN>;
        gpios = <&pio 1 2 GPIO_ACTIVE_HIGH>;
    };
    // a commented-out node { color = <LED_COLOR_ID_RGB>; };
};
"""


class LedsBlockSchema(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.schema = devicejson.load_schema()

    def check(self, block):
        doc = {"schema_version": 1, "id": "dev", "family": "h700", "model": "M", "status": "imported",
               "leds": block}
        return devicejson.check(doc, self.schema)

    def test_fixtures_validate(self):
        names = sorted(p.name for p in FIXTURES.glob("*.json"))
        self.assertEqual(names, ["anbernic-rg-cubexx.json", "anbernic-rg40xx-h.json", "anbernic-rg40xx-v.json"])
        for p in FIXTURES.glob("*.json"):
            with self.subTest(fixture=p.name):
                doc = json.loads(p.read_text(encoding="utf-8"))
                self.assertEqual(devicejson.check(doc, self.schema), [])
                self.assertIn("placeholder", doc["notes"]["/leds"])   # never read as device facts
                self.assertEqual(doc["leds"]["power"], "/sys/class/leds/rgb:kbd_backlight")

    def test_each_backend(self):
        ok = [
            {"backend": "pending", "power": "/sys/class/leds/rgb:kbd_backlight",
             "source": "rocknix:DEVICE_ANALOG_STICKS_LED_CONTROL"},
            {"backend": "multicolor", "zones": [{"name": "left", "nodes": ["/sys/class/leds/l"]},
                                                {"name": "right", "nodes": ["/sys/class/leds/r"]}]},
            {"backend": "rgb-nodes", "zones": [{"name": "all", "leds": [
                {"red": "/sys/class/leds/r", "green": "/sys/class/leds/g", "blue": "/sys/class/leds/b"}]}]},
            {"backend": "serial", "color_order": "grb", "zones": [{"name": "all", "count": 4}],
             "serial": {"device": "/dev/ttyS5", "baud": 115200, "header": [170, 85], "checksum": "sum8",
                        "checksum_from": 2, "trailer": [13]}},
            [{"name": "power", "path": "/sys/class/leds/power"}],   # the importer's plain LEDs
        ]
        for block in ok:
            with self.subTest(block=block):
                self.assertEqual(self.check(block), [])

    def test_what_is_refused(self):
        serial = {"backend": "serial", "zones": [{"name": "all", "count": 4}],
                  "serial": {"device": "/dev/ttyS5", "baud": 115200}}
        bad = []
        b = copy.deepcopy(serial)
        b["serial"]["baud"] = 12345
        bad.append(b)
        b = copy.deepcopy(serial)
        del b["serial"]
        bad.append(b)
        b = copy.deepcopy(serial)
        b["zones"][0]["name"] = "middle"
        bad.append(b)
        b = copy.deepcopy(serial)
        b["zones"][0]["count"] = 0
        bad.append(b)
        b = copy.deepcopy(serial)
        b["serial"]["header"] = [256]
        bad.append(b)
        b = copy.deepcopy(serial)
        b["serial"]["device"] = "/tmp/uart"
        bad.append(b)
        b = copy.deepcopy(serial)
        b["power"] = "/sys/devices/x/brightness"   # an LED class directory only
        bad.append(b)
        b = copy.deepcopy(serial)
        b["color_order"] = "rgbw"
        bad.append(b)
        bad.append({"backend": "multicolor", "zones": [{"name": "all", "nodes": []}]})
        bad.append({"backend": "multicolor", "zones": [{"name": "all", "count": 3}]})
        bad.append({"backend": "laser"})
        bad.append({"backend": "pending", "zones": []})
        bad.append("red")
        for block in bad:
            with self.subTest(block=block):
                self.assertTrue(self.check(block))


class ImporterMapping(unittest.TestCase):
    def test_kernel_led_names(self):
        self.assertEqual(leds.sysfs_name('color = <LED_COLOR_ID_RGB>;\nfunction = LED_FUNCTION_KBD_BACKLIGHT;'),
                         "rgb:kbd_backlight")
        self.assertEqual(leds.sysfs_name('label = "x";\ncolor = <LED_COLOR_ID_RGB>;'), "x")
        self.assertEqual(leds.sysfs_name('color = <9>;\nfunction = "status";\nfunction-enumerator = <2>;'),
                         "rgb:status-2")
        self.assertIsNone(leds.sysfs_name("gpios = <&pio 1 2 0>;"))

    def test_rg40xx_h_is_pending_with_its_power_node(self):
        multi, switches = leds.rgb_nodes(RG40XXH_DTS)
        self.assertEqual(multi, [])
        self.assertEqual(switches, ["rgb:kbd_backlight"])
        block, note = leds.block_for(QUIRK, RG40XXH_DTS)
        self.assertEqual(dict(block), {"backend": "pending", "power": "/sys/class/leds/rgb:kbd_backlight",
                                       "source": "rocknix:DEVICE_ANALOG_STICKS_LED_CONTROL"})
        self.assertIn("Phase 0", note)

    def test_multicolor_nodes_become_one_zone(self):
        block, note = leds.block_for(QUIRK, MULTICOLOR_DTS)
        self.assertEqual(block["backend"], "multicolor")
        self.assertNotIn("power", block)
        self.assertEqual(block["zones"], [{"name": "all", "nodes": ["/sys/class/leds/rgb:indicator-1",
                                                                     "/sys/class/leds/right-stick"]}])
        self.assertIn("Phase 0", note)
        schema = devicejson.load_schema()
        doc = {"schema_version": 1, "id": "dev", "family": "h700", "model": "M", "status": "imported",
               "leds": json.loads(json.dumps(block))}
        self.assertEqual(devicejson.check(doc, schema), [])

    def test_nothing_without_the_quirk(self):
        for facts in ({}, {"DEVICE_ANALOG_STICKS_LED_CONTROL": "false"}):
            with self.subTest(facts=facts):
                self.assertEqual(leds.block_for(facts, RG40XXH_DTS), (None, None))
                doc = {"leds": [{"name": "power", "path": "/sys/class/leds/power"}]}
                notes = {}
                leds.apply_to_device(doc, facts, notes, RG40XXH_DTS)
                self.assertEqual(doc["leds"], [{"name": "power", "path": "/sys/class/leds/power"}])
                self.assertEqual(notes, {})

    def test_plain_leds_are_replaced_and_named(self):
        doc = {"leds": [{"name": "power", "path": "/sys/class/leds/power"}]}
        notes = {}
        leds.apply_to_device(doc, QUIRK, notes, RG40XXH_DTS)
        self.assertEqual(doc["leds"]["backend"], "pending")
        self.assertIn("replaced the plain LED list power", notes["/leds"])


if __name__ == "__main__":
    unittest.main()
