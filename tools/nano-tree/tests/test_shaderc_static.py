"""thimsy-shaderc's static checks (nano/test/unit/shaderc/test_shaderc_static.py), loaded here so that
`tests/run.sh nano` runs them: that file sits beside the C++ tests it checks, outside every directory
the runners discover. Standard library only; run with

  py -3.12 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -k shaderc
"""
from __future__ import annotations

import importlib.util
import os
import sys
import unittest

_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
_PATH = os.path.join(_ROOT, "nano", "test", "unit", "shaderc", "test_shaderc_static.py")
_NAME = "nano_shaderc_static"

_spec = importlib.util.spec_from_file_location(_NAME, _PATH)
_mod = importlib.util.module_from_spec(_spec)  # type: ignore[arg-type]
sys.modules[_NAME] = _mod  # dataclasses and the like look their module up by name
_spec.loader.exec_module(_mod)  # type: ignore[union-attr]

# Re-export the TestCase classes, so the loader here finds them as this module's own.
for _n in dir(_mod):
    _v = getattr(_mod, _n)
    if isinstance(_v, type) and issubclass(_v, unittest.TestCase) and _v is not unittest.TestCase:
        globals()[_n] = _v

if __name__ == "__main__":
    unittest.main()
