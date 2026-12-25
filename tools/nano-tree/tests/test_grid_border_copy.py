"""nano/shade/ThimsyGridBorder.{h,c} is a copy of SurfaceFlinger's (CU-BORDER59-2 in
docs/linux/DECISIONS.md): the reader of the emulators' border ring is one core for both builds. Android
builds it in its renderengine, whose files are in the patch's frameworks-native part; Linux builds nano/
alone. The two copies must stay the same byte for byte, or the builds read a picture differently: a
change goes into both. Run with

  py -3.12 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests
"""
from __future__ import annotations

import os
import sys
import unittest

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
sys.path.insert(0, TOOL_DIR)

from nanotree.config import Layout  # noqa: E402
from nanotree.patchfile import Patch  # noqa: E402

FILTERS = "frameworks/native/libs/renderengine/skia/filters/"
NAMES = ("ThimsyGridBorder.h", "ThimsyGridBorder.c")


def created(section: bytes) -> bytes:
    """The whole file a section creates (its one hunk's added lines)."""
    head, _, body = section.partition(b"\n@@ -0,0 +1")
    if b"\nnew file mode 100644\n" not in head or not body:
        raise AssertionError("not a section that creates a file")
    lines = body.split(b"\n")[1:-1]
    if not all(line.startswith(b"+") for line in lines):
        raise AssertionError("a line that is not an added one")
    return b"".join(line[1:] + b"\n" for line in lines)


class GridBorderCopy(unittest.TestCase):
    def test_both_builds_have_the_same_reader(self):
        sections = {s.path: s.data for s in Patch.parse(Layout(ROOT).read_patch()).sections}
        for name in NAMES:
            with self.subTest(name=name):
                self.assertIn(FILTERS + name, sections)
                android = created(sections[FILTERS + name])
                self.assertGreater(len(android), 5000)
                with open(os.path.join(ROOT, "nano", "shade", name), "rb") as f:
                    self.assertEqual(f.read(), android,
                                     "nano/shade/%s and SurfaceFlinger's differ: make the change in "
                                     "both" % name)


if __name__ == "__main__":
    unittest.main()
