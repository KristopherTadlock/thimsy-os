# SPDX-License-Identifier: MIT
"""IIO-ACCEL: device.json's sensors block (schema/device.d/sensors.schema.json), which the
session's Accel module reads for Screen Orientation's Auto (DECISIONS.md CU-IIO-ACCEL-1).

Standard library only; nothing is built.
"""

import json
import sys
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(LINUX / "tools" / "thimsy-import"))

from thimsy_import import devicejson  # noqa: E402


class TestSensorsBlock(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.schema = devicejson.load_schema(LINUX / "schema" / "device.schema.json")
        cls.doc = json.loads((LINUX / "board/rk3566/devices/anbernic-rg-arc-d.json").read_text(encoding="utf-8"))

    def check(self, sensors) -> list:
        doc = json.loads(json.dumps(self.doc))
        doc["sensors"] = sensors
        return devicejson.check(doc, self.schema)

    def test_a_full_block(self) -> None:
        self.assertEqual(self.check({"accel": {"name": "mxc4005",
                                               "mount_matrix": [0, 1, 0, 1, 0, 0, 0, 0, -1]}}), [])
        self.assertEqual(self.check({"accel": {}}), [])          # first IIO accel, identity mount
        self.assertEqual(self.check({}), [])                     # no sensors declared

    def test_what_it_refuses(self) -> None:
        for bad in ({"anything": 1},                             # a field it does not know
                    {"accel": {"anything": 1}},
                    {"accel": {"name": ""}},
                    {"accel": {"name": "a/b"}},
                    {"accel": {"name": "a b"}},
                    {"accel": {"name": 3}},
                    {"accel": {"mount_matrix": [1, 0, 0]}},      # not 9
                    {"accel": {"mount_matrix": [2, 0, 0, 0, 1, 0, 0, 0, 1]}},
                    {"accel": {"mount_matrix": [0.5, 0, 0, 0, 1, 0, 0, 0, 1]}},
                    "mxc4005"):
            with self.subTest(sensors=bad):
                self.assertTrue(self.check(bad))

    def test_no_shipped_device_has_one_yet(self) -> None:
        # No supported device is known to have an accelerometer; the first one's name and
        # mount matrix are a Phase 0 check (modules/accel.rs), not a guess in a device.json.
        for f in sorted(LINUX.glob("board/*/devices/*.json")):
            self.assertNotIn("sensors", json.loads(f.read_text(encoding="utf-8")), f.name)


if __name__ == "__main__":
    unittest.main(verbosity=2)
