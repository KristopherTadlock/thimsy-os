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


def load_tests(loader, standard_tests, pattern):
    suite = unittest.TestSuite()
    if util.MODE == "slow":   # quick tests only, as tests/util.py's TestCase selects them
        return suite
    if FIXTURE_DIR not in sys.path:
        sys.path.insert(0, FIXTURE_DIR)   # the tests import http_fixture beside them
    suite.addTests(loader.discover(FIXTURE_DIR, pattern="test_*.py", top_level_dir=FIXTURE_DIR))
    return suite
