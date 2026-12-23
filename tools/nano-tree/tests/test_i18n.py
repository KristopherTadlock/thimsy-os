"""Nano's own check of its translation files (nano/test/i18n_check.py), run here as well.

It is a Soong host test, which no CI job of the Linux port builds, so a text without a translation went
unseen until somebody ran it by hand (CU-BATCH-NEXT3-3).

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_i18n.py
"""
from __future__ import annotations

import os
import subprocess
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
NANO = os.path.join(ROOT, "nano")


class I18n(unittest.TestCase):
    def test_every_text_has_its_translations(self):
        r = subprocess.run([sys.executable, "-B", os.path.join(NANO, "test", "i18n_check.py"), NANO],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=600)
        out = r.stdout.decode("utf-8", "replace")
        self.assertEqual(r.returncode, 0, out[-6000:])
        self.assertNotIn("skipped", out)


if __name__ == "__main__":
    unittest.main()
