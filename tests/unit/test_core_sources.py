"""core_sources.py: mods/retroarch-cores.src.lock, the source commit of each Linux core, read
from the Android build's pinned buildbot binaries (docs/linux/IMPLEMENTATION.md E.3, I10).

The real-cache test runs only with THIMSY_TEST_CACHE (the build's work/cache); everything else
uses zips it writes itself."""
import contextlib
import hashlib
import io
import os
import re
import zipfile

from tests import util

cs = util.load_script("core_sources")


def quiet_main(argv):
    """cs.main(argv) with its output captured (returned with the exit status)."""
    out = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
        code = cs.main(argv)
    return code


def so_bytes(*strings):
    """A stand-in for a core's .so: binary noise around NUL-terminated strings."""
    out = b"\x7fELF\x02\x01\x01" + bytes(range(1, 32))
    for s in strings:
        out += b"\x00\x01\x02" + s.encode() + b"\x00"
    return out


class TestHashCandidates(util.TestCase):
    def test_version_and_hash(self):
        self.assertEqual(cs.commit_from_binary(so_bytes("snes9x", "1.62.3 abc1234")), "short:abc1234")
        self.assertEqual(cs.commit_from_binary(so_bytes("v2.0-rc1 0a1b2c3d4e")), "short:0a1b2c3d4e")
        self.assertEqual(cs.commit_from_binary(so_bytes("1.0.0-a1b2c3d")), "short:a1b2c3d")

    def test_bare_hash(self):
        self.assertEqual(cs.commit_from_binary(so_bytes("Genesis Plus GX", "7f3e2a1")), "short:7f3e2a1")

    def test_versioned_hash_wins_over_bare(self):
        self.assertEqual(cs.commit_from_binary(so_bytes("1.2 abc1234", "deadbe1")), "short:abc1234")

    def test_ignores_words_numbers_and_md5_tables(self):
        data = so_bytes("deadbeef", "12345678", "0123456789abcdef0123456789abcdef", "Mesen 0.9.9",
                        "0x1234abcd")
        self.assertEqual(cs.commit_from_binary(data), "pending:no-hash")

    def test_ambiguous(self):
        self.assertEqual(cs.commit_from_binary(so_bytes("1.0 abc1234", "2.0 def5678")), "pending:ambiguous")


class TestSourceLock(util.TestCase):
    def make_zip(self, name, so):
        path = self.path("tmp.zip")
        with zipfile.ZipFile(path, "w") as z:
            z.writestr(name.replace(".zip", ""), so)
        with open(path, "rb") as f:
            data = f.read()
        sha = hashlib.sha256(data).hexdigest()
        self.write("cache/emulators/buildbot/" + sha, data)
        return sha

    def setUp(self):
        super().setUp()
        sha = self.make_zip("snes9x_libretro_android.so.zip", so_bytes("1.62.3 abc1234"))
        self.snes_sha = sha
        lock = ["# test lock",
                "snes9x_libretro_android.so.zip  %s  https://example.invalid/s.zip" % sha,
                "mgba_libretro_android.so.zip  %s  https://example.invalid/m.zip" % ("0" * 64),
                "fake08_libretro_android.so.zip  bundled"]
        self.lock = self.write("retroarch-cores.lock", "\n".join(lock) + "\n")
        self.out = self.path("retroarch-cores.src.lock")

    def run_main(self, *extra):
        return quiet_main(["--lock", self.lock, "--cache", self.path("cache"), "--out", self.out] + list(extra))

    def rows(self):
        return cs.read_src_lock(self.out)

    def test_writes_every_linux_core(self):
        self.assertEqual(self.run_main(), 0)
        rows = self.rows()
        self.assertEqual(sorted(rows), sorted(set(cs.LINUX_CORES) - cs.LINUX_PINNED))
        self.assertEqual(rows["snes9x"], ("https://github.com/libretro/snes9x", "short:abc1234",
                                          "snes9x_libretro_android.so.zip@" + self.snes_sha))
        self.assertEqual(rows["mgba"][1], "pending:not-in-cache")
        self.assertEqual(rows["fake08"][1], "pending:bundled")
        self.assertEqual(rows["yabasanshiro"][1], "pending:not-in-android-build")
        self.assertNotIn("melondsds", rows)   # Linux-pinned: no line (CU-PARITY03-4)
        self.assertEqual(rows["flycast"][1], "pending:not-in-lock")
        with open(self.out, encoding="utf-8") as f:
            text = f.read()
        self.assertTrue(text.startswith("# The source commit"))
        self.assertNotIn("\r", text)

    def test_keeps_a_resolved_commit(self):
        full = "abc1234" + "f" * 33
        self.assertEqual(self.run_main(), 0)
        with open(self.out, encoding="utf-8") as f:
            text = f.read().replace("short:abc1234", full)
        with open(self.out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        self.assertEqual(self.run_main(), 0)
        self.assertEqual(self.rows()["snes9x"][1], full)

    def test_a_commit_chosen_by_hand_for_a_bundled_core_is_kept(self):
        # Batch parity-1: fake08 is the base image's bundled core on Android, so no binary names
        # its commit; the one chosen by hand (the branch head at the nightlies' hour, written
        # with an "~at:" source) stays while Android's lock still bundles it.
        full = "8" * 40
        self.assertEqual(self.run_main(), 0)
        with open(self.out, encoding="utf-8") as f:
            text = f.read()
        text = text.replace("pending:bundled", full).replace(
            "fake08_libretro_android.so.zip@bundled", "fake08_libretro_android.so.zip@bundled~at:2026-12-05T05:00:00Z")
        with open(self.out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        self.assertEqual(self.run_main(), 0)
        self.assertEqual(self.rows()["fake08"][1:], (full, "fake08_libretro_android.so.zip@bundled~at:2026-12-05T05:00:00Z"))

    def test_drops_a_commit_whose_source_changed(self):
        self.assertEqual(self.run_main(), 0)
        with open(self.out, encoding="utf-8") as f:
            text = f.read().replace("short:abc1234", "abc1234" + "f" * 33)
        with open(self.out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        sha = self.make_zip("snes9x_libretro_android.so.zip", so_bytes("1.63 0011aab"))
        with open(self.lock, encoding="utf-8") as f:
            lock = f.read().replace(self.snes_sha, sha)
        with open(self.lock, "w", encoding="utf-8") as f:
            f.write(lock)
        self.assertEqual(self.run_main(), 0)
        self.assertEqual(self.rows()["snes9x"][1], "short:0011aab")

    def test_resolve_uses_the_lookup(self):
        calls = []

        def fake(repo, short, timeout=20.0):
            calls.append((repo, short))
            return short + "e" * (40 - len(short))
        orig = cs.resolve_short
        cs.resolve_short = fake
        try:
            self.assertEqual(self.run_main("--resolve"), 0)
        finally:
            cs.resolve_short = orig
        self.assertEqual(calls, [("https://github.com/libretro/snes9x", "abc1234")])
        self.assertEqual(self.rows()["snes9x"][1], "abc1234" + "e" * 33)

    def run_at(self, *cores, at="2026-12-05T05:00:00Z"):
        """--resolve --at AT with a --core per name, GitHub replaced by fakes; returns the
        commit_at calls."""
        calls = []

        def fake_at(repo, branch, when, timeout=20.0):
            calls.append((repo, branch, when))
            return "d" * 40

        def fake_short(repo, short, timeout=20.0):
            return None
        orig = cs.commit_at, cs.resolve_short
        cs.commit_at, cs.resolve_short = fake_at, fake_short
        try:
            args = ["--resolve", "--at", at]
            for c in cores:
                args += ["--core", c]
            self.assertEqual(self.run_main(*args), 0)
        finally:
            cs.commit_at, cs.resolve_short = orig
        return calls

    def add_lock_line(self, line):
        with open(self.lock, "a", encoding="utf-8") as f:
            f.write(line + "\n")

    def test_at_takes_the_branch_head_at_the_nightly_hour(self):
        # BUILD-2: no binary in the cache, so the commit is the head of the branch the buildbot
        # builds at the hour the nightly was built; SameBoy's branch is upstream's libretro one.
        self.add_lock_line("sameboy_libretro_android.so.zip  %s  https://example.invalid/g.zip" % ("1" * 64))
        calls = self.run_at("mgba", "sameboy", "snes9x", "fake08", "yabasanshiro")
        self.assertEqual(calls, [
            ("https://github.com/libretro/mgba", None, "2026-12-05T05:00:00Z"),
            ("https://github.com/LIJI32/SameBoy", "libretro", "2026-12-05T05:00:00Z"),
        ])
        rows = self.rows()
        self.assertEqual(rows["mgba"][1:], ("d" * 40, "mgba_libretro_android.so.zip@%s~at:2026-12-05T05:00:00Z"
                                            % ("0" * 64)))
        self.assertEqual(rows["sameboy"][0], "https://github.com/LIJI32/SameBoy")
        # Read from the binary, bundled, or not Android's: never looked up by time.
        self.assertEqual(rows["snes9x"][1], "short:abc1234")
        self.assertEqual(rows["fake08"][1], "pending:bundled")
        self.assertEqual(rows["yabasanshiro"][1], "pending:not-in-android-build")
        self.assertNotIn("melondsds", rows)   # Linux-pinned: never in the lock
        # Only the cores named: a5200 stays pending.
        self.assertEqual(rows["bsnes"][1], "pending:not-in-lock")

    def test_a_commit_found_by_time_is_kept_until_androids_file_changes(self):
        self.run_at("mgba")
        self.assertEqual(self.run_main(), 0)  # offline, no --at
        self.assertEqual(self.rows()["mgba"][1], "d" * 40)
        self.assertTrue(self.rows()["mgba"][2].endswith("~at:2026-12-05T05:00:00Z"))
        with open(self.lock, encoding="utf-8") as f:
            lock = f.read().replace("0" * 64, "2" * 64)
        with open(self.lock, "w", encoding="utf-8") as f:
            f.write(lock)
        self.assertEqual(self.run_main(), 0)
        self.assertEqual(self.rows()["mgba"], ("https://github.com/libretro/mgba", "pending:not-in-cache",
                                               "mgba_libretro_android.so.zip@" + "2" * 64))

    def test_a_short_hash_from_the_cache_wins_over_a_time_lookup(self):
        self.run_at("mgba")
        self.make_zip("mgba_libretro_android.so.zip", so_bytes("0.10 0123abc"))
        sha = self.make_zip("mgba_libretro_android.so.zip", so_bytes("0.10 0123abc"))
        with open(self.lock, encoding="utf-8") as f:
            lock = f.read().replace("0" * 64, sha)
        with open(self.lock, "w", encoding="utf-8") as f:
            f.write(lock)
        self.assertEqual(self.run_main(), 0)
        self.assertEqual(self.rows()["mgba"][1], "short:0123abc")

    def test_a_hand_picked_commit_of_a_linux_only_core_is_kept(self):
        self.assertEqual(self.run_main(), 0)
        with open(self.out, encoding="utf-8") as f:
            text = f.read().replace("pending:not-in-android-build", "e" * 40, 1)
        with open(self.out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        self.assertEqual(self.run_main(), 0)
        picked = [c for c, r in self.rows().items() if r[1] == "e" * 40]
        self.assertEqual(len(picked), 1)

    def test_at_arguments(self):
        for args in (["--at", "2026-12-05T05:00:00Z", "--core", "mgba"],
                     ["--resolve", "--at", "2026-12-05T05:00:00Z"],
                     ["--resolve", "--at", "2026-12-05", "--core", "mgba"],
                     ["--resolve", "--at", "2026-12-05T05:00:00Z", "--core", "nosuch"]):
            with self.subTest(args=args):
                with self.assertRaises(SystemExit) as cm:
                    self.run_main(*args)
                self.assertEqual(cm.exception.code, 2)

    AT = "2026-12-05T05:00:00Z"

    def commit_at(self, repo, branch, commits, head):
        """cs.commit_at over a made-up history (sha: (date, parents)), GitHub's list sorted by date
        with every reachable commit, two to a page; and the paths asked for."""
        seen = []

        def fake_api(_repo, path, timeout=20.0):
            seen.append(path)
            if path == "":
                return {"default_branch": "main"}
            start = re.match(r"/commits\?sha=([^&]+)&per_page=100$", path).group(1)
            todo, reach = [commits.get(start) and start or head], set()
            while todo:
                c = todo.pop()
                if c not in reach:
                    reach.add(c)
                    todo += [p for p in commits[c][1] if p in commits]
            first = commits.get(start) and start or head
            rest = sorted(reach - {first}, key=lambda c: commits[c][0], reverse=True)
            return [{"sha": c, "commit": {"committer": {"date": commits[c][0]}},
                     "parents": [{"sha": p} for p in commits[c][1]]} for c in ([first] + rest)[:2]]
        orig = cs.github_api
        cs.github_api = fake_api
        try:
            return cs.commit_at(repo, branch, self.AT), seen
        finally:
            cs.github_api = orig

    # FBNeo's morning (read from GitHub 2026-12-22): upstream's 72481e64 of the evening before came
    # in with the merge of 07:27, after the nightly's hour. The newest by date at 05:00 is 72481e64,
    # which the branch did not have and which has no libretro folder.
    FBNEO = {"20b55252" * 5: ("2026-12-05T07:27:21Z", ["ed65bcf5" * 5, "a4dfa0c9" * 5]),
             "a4dfa0c9" * 5: ("2026-12-05T07:27:21Z", ["ed65bcf5" * 5, "7a3b0558" * 5]),
             "7a3b0558" * 5: ("2026-12-05T07:26:16Z", ["72481e64" * 5]),
             "72481e64" * 5: ("2026-12-04T22:44:37Z", ["db10982b" * 5]),
             "ed65bcf5" * 5: ("2026-12-04T22:34:27Z", ["db10982b" * 5]),
             "db10982b" * 5: ("2026-12-04T22:16:27Z", [])}

    def test_commit_at_stays_on_the_branchs_own_line(self):
        found, seen = self.commit_at("https://github.com/o/r", None, self.FBNEO, "20b55252" * 5)
        self.assertEqual(found, "ed65bcf5" * 5)
        self.assertEqual(seen, ["", "/commits?sha=main&per_page=100",
                                "/commits?sha=%s&per_page=100" % ("ed65bcf5" * 5)])

    def test_commit_at_asks_for_the_cores_own_branch(self):
        found, seen = self.commit_at("https://github.com/o/r", "libretro", self.FBNEO, "ed65bcf5" * 5)
        self.assertEqual(found, "ed65bcf5" * 5)
        self.assertEqual(seen, ["/commits?sha=libretro&per_page=100"])

    def test_commit_at_a_branch_younger_than_the_nightly(self):
        self.assertIsNone(self.commit_at("https://github.com/o/r", "main",
                                         {"b" * 40: ("2026-12-06T00:00:00Z", [])}, "b" * 40)[0])

    def test_the_locks_commits_by_time_are_on_their_branchs_line(self):
        # The four cores whose newest commit by date was not their branch's (BUILD-2's lookup of
        # 2026-12-20): a pull request's commit merged later (mGBA, SwanStation) or upstream's
        # (FBNeo, PCSX ReARMed). FBNeo's commit is read from Android's binary, the others are the
        # heads GitHub's record of pushes gives for that hour.
        rows = cs.read_src_lock(cs.OUT)
        self.assertEqual({c: rows[c][1][:8] for c in ("fbneo", "mgba", "pcsx_rearmed", "swanstation")},
                         {"fbneo": "20b55252", "mgba": "1cf9aba0", "pcsx_rearmed": "921faa09",
                          "swanstation": "631f0fb3"})
        self.assertNotIn("~at:", rows["fbneo"][2])

    def test_fbneos_tables_and_core_are_one_commit(self):
        with open(os.path.join(util.ROOT, "mods", "buttonmap-arcade", "fbneo.tsv"), encoding="utf-8") as f:
            table = re.search(r"(?m)^#upstream\tlibretro/FBNeo ([0-9a-f]{40})$", f.read()).group(1)
        self.assertEqual(cs.read_src_lock(cs.OUT)["fbneo"][1], table)

    def test_dry_run_writes_nothing(self):
        self.assertEqual(self.run_main("--dry-run"), 0)
        self.assertFalse(os.path.exists(self.out))

    def test_unreadable_zip_is_pending(self):
        self.write("cache/emulators/buildbot/" + "0" * 64, b"not a zip")
        self.assertEqual(self.run_main(), 0)
        self.assertEqual(self.rows()["mgba"][1], "pending:unreadable")

    def test_android_lock_names_exist(self):
        # Every Linux core that has an Android build names a file the real lock pins.
        lock = cs.read_lock(cs.LOCK)
        for core, (repo, name) in cs.LINUX_CORES.items():
            self.assertTrue(repo.startswith("https://github.com/"), core)
            if name is not None:
                self.assertIn(name, lock, core)


class TestRealCache(util.TestCase):
    def test_real_cache(self):
        if not util.TEST_CACHE or not os.path.isdir(os.path.join(util.TEST_CACHE, "emulators", "buildbot")):
            self.skipTest("THIMSY_TEST_CACHE has no emulators/buildbot (the build's downloads)")
        out = self.path("src.lock")
        self.assertEqual(quiet_main(["--cache", util.TEST_CACHE, "--out", out]), 0)
        rows = cs.read_src_lock(out)
        self.assertEqual(sorted(rows), sorted(set(cs.LINUX_CORES) - cs.LINUX_PINNED))
