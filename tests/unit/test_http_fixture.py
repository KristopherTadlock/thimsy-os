# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""Runs the Http seam's fixture-server tests (nano/test/host/fixtures/http/test_http_fixture.py,
CU-HTTP-SEAM) in tests/run.sh quick and all, so the server the E2E tests and mini_server.h rely on
is checked on every run (CU-W40-A3-2). The tests stay beside the fixture; this module only loads
them. They take a few seconds and need only Python's standard library.
"""
import os
import sys
import unittest

from tests import util

FIXTURE_DIR = os.path.join(util.ROOT, "nano", "test", "host", "fixtures", "http")


def fixture_tests(outer):
    """The fixture's own tests, found by a loader of their own. unittest's loader keeps the
    top-level folder of its last discover(); on Python 3.12 and older, discovering the fixture's
    folder with the loader that is walking tests/ would leave that loader rooted at the fixture, and
    every module after this one would fail with "Path must be within the project". OUTER only
    lends its -k patterns."""
    inner = unittest.TestLoader()
    inner.testNamePatterns = outer.testNamePatterns
    if FIXTURE_DIR not in sys.path:
        sys.path.insert(0, FIXTURE_DIR)   # the tests import http_fixture beside them
    return inner.discover(FIXTURE_DIR, pattern="test_*.py", top_level_dir=FIXTURE_DIR)


def load_tests(loader, standard_tests, pattern):
    suite = unittest.TestSuite()
    suite.addTests(standard_tests)   # LoaderTest below
    if util.MODE == "slow":   # quick tests only, as tests/util.py's TestCase selects them
        return suite
    suite.addTests(fixture_tests(loader))
    return suite


class LoaderTest(util.TestCase):
    def test_the_loader_walking_tests_is_left_alone(self):
        class Outer(unittest.TestLoader):
            discovered = []

            def discover(self, start_dir, *args, **kwargs):
                self.discovered.append(start_dir)
                return super().discover(start_dir, *args, **kwargs)

        outer = Outer()
        outer.testNamePatterns = ["*no_such_test_name*"]
        self.assertEqual(fixture_tests(outer).countTestCases(), 0)   # -k still selects
        outer.testNamePatterns = None
        self.assertGreater(fixture_tests(outer).countTestCases(), 0)
        self.assertEqual(outer.discovered, [])
