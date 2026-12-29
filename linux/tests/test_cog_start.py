# SPDX-License-Identifier: MIT
"""cog-start's folders (CU-DATA-ROOM-3), run with a fake cog: WebKit's old "wpe" ones are emptied once."""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

START = Path(__file__).resolve().parents[1] / "gpl/package/thimsy-cog/cog-start"


@unittest.skipUnless(os.name == "posix" and shutil.which("sh"), "needs a POSIX system")
class CogStartFolders(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        for name, text in (("cog", 'echo "cog $*"\n'), ("dbus-run-session", 'shift\nexec "$@"\n')):
            tool = self.root / "bin" / name
            tool.parent.mkdir(exist_ok=True)
            tool.write_text("#!/bin/sh\n" + text, encoding="utf-8")
            tool.chmod(0o755)

    def put(self, *names):
        for name in names:
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(name, encoding="utf-8")

    def files(self):
        """Every file under data and cache, with what it says."""
        return {p.relative_to(self.root).as_posix(): p.read_text(encoding="utf-8")
                for top in ("data", "cache") for p in (self.root / top).rglob("*") if p.is_file()}

    def start(self):
        env = dict(os.environ, PATH="%s:%s" % (self.root / "bin", os.environ["PATH"]),
                   XDG_DATA_HOME=str(self.root / "data"), XDG_CACHE_HOME=str(self.root / "cache"))
        out = subprocess.run(["sh", str(START), "https://example.org/"], env=env, capture_output=True, text=True)
        self.assertEqual((out.returncode, out.stderr), (0, ""))
        self.assertTrue(out.stdout.startswith("cog --platform=drm "), out.stdout)
        self.assertIn(" --cookie-jar=text:%s/data/cog/cookies.txt " % self.root, out.stdout)
        self.assertTrue(out.stdout.endswith(" https://example.org/\n"), out.stdout)

    def test_the_first_start(self):
        self.start()
        self.assertEqual(self.files(), {})
        self.assertEqual(sorted(p.name for p in (self.root / "data").iterdir()), ["cog"])
        self.assertEqual(sorted(p.name for p in (self.root / "cache").iterdir()), ["cog"])

    def test_kept_pages_go_and_what_sites_stored_stays(self):
        self.put("data/cog/cookies.txt", "data/cog/tabs.json", "cache/cog/filters/x",
                 "data/wpe/localstorage/https_example.org_0.localstorage", "data/wpe/databases/indexeddb/v1/x",
                 "data/wpe/storage/salt", "cache/wpe/HSTS/hsts-storage.sqlite", "cache/wpe/CacheStorage/a/x",
                 "cache/wpe/WebKitCache/Version 17/Records/x", "cache/wpe/WebKitCache/Version 17/Blobs/x")
        self.start()
        self.assertEqual(self.files(), {
            "data/cog/cookies.txt": "data/cog/cookies.txt",
            "data/cog/tabs.json": "data/cog/tabs.json",
            "cache/cog/filters/x": "cache/cog/filters/x",
            "data/cog/localstorage/https_example.org_0.localstorage":
                "data/wpe/localstorage/https_example.org_0.localstorage",
            "data/cog/databases/indexeddb/v1/x": "data/wpe/databases/indexeddb/v1/x",
            "data/cog/storage/salt": "data/wpe/storage/salt",
            "cache/cog/HSTS/hsts-storage.sqlite": "cache/wpe/HSTS/hsts-storage.sqlite",
            "cache/cog/CacheStorage/a/x": "cache/wpe/CacheStorage/a/x",
        })
        self.assertFalse((self.root / "data/wpe").exists())
        self.assertFalse((self.root / "cache/wpe").exists())

    def test_the_new_cache_stays_at_the_next_starts(self):
        self.put("cache/cog/WebKitCache/Version 17/Records/x", "data/cog/localstorage/x")
        before = self.files()
        self.start()
        self.start()
        self.assertEqual(self.files(), before)

    def test_a_move_that_was_cut_short_goes_on(self):
        self.put("data/cog/storage/salt", "data/wpe/localstorage/x")
        self.start()
        self.assertEqual(sorted(self.files()), ["data/cog/localstorage/x", "data/cog/storage/salt"])
        self.assertFalse((self.root / "data/wpe").exists())

    def test_what_has_a_newer_one_is_kept_out_of_the_games_sight(self):
        """An older system ran after the move and made "wpe" again: the newer folder wins, the other goes under
        Cog's, which games do not see."""
        self.put("data/cog/localstorage/x", "data/cog/cookies.txt", "data/wpe/localstorage/x", "data/wpe/.hidden")
        self.start()
        after = {"data/cog/localstorage/x": "data/cog/localstorage/x", "data/cog/cookies.txt": "data/cog/cookies.txt",
                 "data/cog/wpe/localstorage/x": "data/wpe/localstorage/x", "data/cog/wpe/.hidden": "data/wpe/.hidden"}
        self.assertEqual(self.files(), after)
        self.assertFalse((self.root / "data/wpe").exists())
        self.start()
        self.assertEqual(self.files(), after)


if __name__ == "__main__":
    unittest.main()
