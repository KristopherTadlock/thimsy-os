"""nano-144's monitor-mode rules and their C++ copy (docs/linux/DECISIONS.md CU-W40-D7-1).

nano/test/fixtures/monitor_policy/cases.tsv is what GammaosScreenArrangement.java and GammaosEdid.java
answer, as the patch holds them; NanoMonitorPolicy_test (check-unit-0) holds nano/NanoMonitorPolicy.cpp
to it. This checks that the fixture is still the Java's own answers: a change to the Java in the patch
without a new fixture fails here. Needs a JDK; skipped without one, or failed with THIMSY_NEED_JAVA=1
(GitHub).

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_monitor_policy.py
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
GEN = os.path.join(ROOT, "tools", "monitor-policy", "gen_cases.py")


class MonitorPolicyFixture(unittest.TestCase):
    def test_fixture_is_the_java_answers(self):
        if not (shutil.which("javac") and shutil.which("java")):
            if os.environ.get("THIMSY_NEED_JAVA") == "1":
                self.fail("THIMSY_NEED_JAVA=1, but no JDK on PATH")
            self.skipTest("no JDK")
        proc = subprocess.run([sys.executable, GEN, "--check"], capture_output=True, text=True, timeout=300)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)


if __name__ == "__main__":
    unittest.main()
