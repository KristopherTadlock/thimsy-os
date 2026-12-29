# SPDX-License-Identifier: MIT
"""cog-start's page cache on a small /storage (CU-DATA-ROOM-5), run with a fake cog, df and du."""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

START = Path(__file__).resolve().parents[1] / "gpl/package/thimsy-cog/cog-start"
GIB = 1 << 20  # in kB


@unittest.skipUnless(os.name == "posix" and shutil.which("sh"), "needs a POSIX system")
class CogStartCache(unittest.TestCase):
    def run_start(self, storage_kb, cache_kb):
        """What is left of the browser's folders, and what cog was started with."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            tools, data, cache = root / "bin", root / "data", root / "cache"
            tools.mkdir()

            def tool(name, text):
                (tools / name).write_text("#!/bin/sh\n" + text, encoding="utf-8")
                (tools / name).chmod(0o755)

            tool("cog", 'echo "cog $*"\n')
            tool("dbus-run-session", 'shift\nexec "$@"\n')
            tool("df", "echo 'Filesystem 1024-blocks Used Available Capacity Mounted on'\n"
                       "echo '/dev/x %d 1 1 1%% /storage'\n" % storage_kb)
            kept = ["data/cog/cookies.txt", "data/cog/localstorage/x", "cache/cog/filters/x"]
            if cache_kb is not None:
                tool("du", 'echo "%d $2"\n' % cache_kb)
                kept.append("cache/cog/WebKitCache/Version 17/x")
            for name in kept:
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_text("x", encoding="utf-8")
            env = dict(os.environ, PATH="%s:%s" % (tools, os.environ["PATH"]), XDG_DATA_HOME=str(data),
                       XDG_CACHE_HOME=str(cache))
            out = subprocess.run(["sh", str(START), "https://example.org/"], env=env, capture_output=True, text=True)
            self.assertEqual(out.returncode, 0, out.stderr)
            self.assertTrue(out.stdout.startswith("cog --platform=drm "), out.stdout)
            self.assertTrue(out.stdout.endswith(" https://example.org/\n"), out.stdout)
            for name in kept[:3]:
                self.assertTrue((root / name).is_file(), name)
            return (cache / "cog/WebKitCache").exists()

    def test_a_big_cache_on_a_small_storage_goes(self):
        self.assertFalse(self.run_start(244 * 1024, 48 * 1024 + 1))

    def test_a_cache_within_the_limit_stays(self):
        self.assertTrue(self.run_start(244 * 1024, 48 * 1024))

    def test_a_larger_storage_keeps_any_cache(self):
        self.assertTrue(self.run_start(GIB, 900 * 1024))

    def test_the_first_start_has_no_cache(self):
        self.assertFalse(self.run_start(244 * 1024, None))


if __name__ == "__main__":
    unittest.main()
