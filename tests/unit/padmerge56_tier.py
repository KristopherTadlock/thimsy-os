"""The slow tier for the padmerge56 tests.

The padmerge56 modules are heavy (g++ and javac builds, parses of the 19 MB patch). tests/run.sh quick, which
scripts/build.sh runs first, keeps a fast core of them; the heavy ones carry slow_tier and run in
`tests/run.sh slow` and `tests/run.sh all`. Unlike util.slow, a class marked here is skipped before its
setUpClass, so its parses and builds cost nothing in quick; on a method of a plain unittest.TestCase it skips
that test.
"""
import unittest

from tests import util

IN_SLOW_TIER = util.MODE in ("slow", "all")


def slow_tier(obj):
    """Marks a test, or a whole test class, heavy: it runs only in tests/run.sh slow|all."""
    return util.slow(unittest.skipUnless(IN_SLOW_TIER, "slow padmerge56 test (tests/run.sh slow)")(obj))
