# SPDX-License-Identifier: MIT
"""parity-02: the Linux image ships the generated game systems list.

linux/build.sh writes gammaos/nano_systems.json into the asset export with
HEAD's scripts/nano_systems.py --linux before the assets filter, and
assets.list keeps it, so thimsy-data installs it at
/usr/share/thimsy/system/etc/gammaos/nano_systems.json — Nano's
kBundledSystems through the /system/etc link.
"""
from __future__ import annotations

import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent


class SystemsAssetTest(unittest.TestCase):
    def test_assets_list_keeps_the_systems_file(self):
        text = (LINUX / "package" / "thimsy-data" / "assets.list").read_text(encoding="utf-8")
        self.assertIn("keep\tgammaos/nano_systems.json\t", text)

    def test_build_writes_it_before_the_filter(self):
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        write = build.index('nano_systems.py" --linux')
        filt = build.index("assets_allowlist.py\" filter")
        self.assertLess(write, filt)
        self.assertIn('"$assets/export/gammaos/nano_systems.json"', build)
        self.assertIn('"$assets/export/nano_xmb/daijishou"', build)
        self.assertIn('"$assets/export/nano_xmb/icons_retroarch"', build)


if __name__ == "__main__":
    unittest.main()
