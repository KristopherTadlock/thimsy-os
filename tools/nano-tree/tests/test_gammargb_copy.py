"""nano/GammaRgbProcess.h is a copy of SurfaceFlinger's gammargb/GammaRgbProcess.h (W40-D12,
docs/linux/DECISIONS.md CU-W40-D12-1): Follow Screen's sampler is shared code, and Linux builds Nano
from nano/ alone, so Nano keeps the selection pipeline it shares with SurfaceFlinger's sampler in its
own folder. The two must stay byte for byte the same, or Nano's and SurfaceFlinger's LED colours
drift apart on Android. Compared with the sibling as `compose` exports it (upstream.json's
`siblings`, under work/nano-composed/_siblings/); skipped where nothing was composed. Run with

  py -3.12 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests
"""
from __future__ import annotations

import json
import os
import unittest

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
SIBLING = "frameworks/native/services/surfaceflinger/gammargb/GammaRgbProcess.h"
COPY = os.path.join(ROOT, "nano", "GammaRgbProcess.h")
EXPORTED = os.path.join(ROOT, "work", "nano-composed", "_siblings", *SIBLING.split("/"))


class GammaRgbCopy(unittest.TestCase):
    def test_still_a_sibling(self):
        """compose still exports the original, so the copy can be checked against it."""
        with open(os.path.join(TOOL_DIR, "upstream.json"), encoding="utf-8") as f:
            self.assertIn(SIBLING, json.load(f)["siblings"])

    def test_copy_is_the_sibling(self):
        if not os.path.isfile(EXPORTED):
            self.skipTest("no composed sibling (run nano_tree.py compose)")
        with open(COPY, "rb") as a, open(EXPORTED, "rb") as b:
            self.assertEqual(a.read(), b.read(),
                             "nano/GammaRgbProcess.h differs from SurfaceFlinger's: copy it again")

    def test_dependency_free(self):
        """The copy stays includable by every Nano build: the standard library only."""
        with open(COPY, encoding="utf-8") as f:
            includes = [l.split()[1] for l in f if l.startswith("#include")]
        self.assertEqual(includes, ["<algorithm>", "<cmath>", "<cstdint>", "<cstdio>", "<string>"])


if __name__ == "__main__":
    unittest.main()
