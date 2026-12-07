"""The arcade tables' drift guard (arcade_controls_plan.md §9): check_arcade_tables.py fails the build
(mods/10-update-emulators.sh) when a shipped arcade core's lock hash, or its shipped .so's size or
SHA-256, is not what its table was made from, unless ALLOW_STALE=1; and it tells refresh_cores.sh which
tables a lock refresh made stale."""
import hashlib
import os

from tests import util

cat = util.load_script("check_arcade_tables")

SO = b"\x7fELF fake core"


def table(core, lock, size, so_sha="-"):
    return ("#core\t%s\n#lockSha256\t%s\n#soSize\t%s\n#soSha256\t%s\n#layout\tstd\tb,a\nsf2\t-\tstick\n"
            % (core, lock, size, so_sha))


class Guard(util.TestCase):
    def setUp(self):
        super().setUp()
        self.lock = self.write("lock", "# nightlies of x\nfbneo_libretro_android.so.zip  %s  u\n"
                                       "mamearcade_libretro_android.so.zip  %s  u\n" % ("a" * 64, "b" * 64))
        self.tables = self.path("tables")
        os.makedirs(self.tables)
        self.cores = self.path("cores")
        os.makedirs(self.cores)
        self.write("cores/fbneo_libretro_android.so", SO)
        self.write("cores/mamearcade_libretro_android.so", SO)
        self.write("tables/fbneo.tsv", table("fbneo", "a" * 64, len(SO), hashlib.sha256(SO).hexdigest()))
        self.write("tables/mame.tsv", table("mamearcade", "b" * 64, len(SO)))

    def run_guard(self, *extra, env=None):
        return util.run_script("check_arcade_tables", self.lock, self.tables, "--cores", self.cores, *extra,
                               env=dict(os.environ, **(env or {})))

    def test_matching_tables_pass(self):
        self.assertEqual([], cat.problems(self.lock, self.tables, self.cores))
        self.assertIn("match the shipped cores", self.assertOk(self.run_guard()).stdout)

    def test_another_core_zip_fails_unless_allow_stale(self):
        self.write("tables/mame.tsv", table("mamearcade", "c" * 64, len(SO)))
        self.assertFails(self.run_guard(), "mame.tsv was made for mamearcade " + "c" * 64, "ALLOW_STALE=1")
        proc = self.assertOk(self.run_guard(env={"ALLOW_STALE": "1"}))
        self.assertIn("shipped anyway (ALLOW_STALE=1)", proc.stderr)

    def test_the_shipped_so_must_be_the_headers(self):
        self.write("tables/mame.tsv", table("mamearcade", "b" * 64, len(SO) + 1))
        self.assertFails(self.run_guard(), "the shipped one is %d" % len(SO))
        self.write("tables/mame.tsv", table("mamearcade", "b" * 64, len(SO)))
        self.write("tables/fbneo.tsv", table("fbneo", "a" * 64, len(SO), "0" * 64))
        self.assertFails(self.run_guard(), "fbneo.tsv: the shipped .so's SHA-256")
        # "-" (not read from the core zip yet) checks the size only.
        self.write("tables/fbneo.tsv", table("fbneo", "a" * 64, len(SO), "-"))
        self.assertOk(self.run_guard())

    def test_behind_the_names_wrapper_the_real_core_is_checked(self):
        """Should Thimsy's MAME names wrapper be installed (tools/arcade-core-wrap: a documented option the
        image does not ship), the core it loads is in cores/thimsy-real/: the guard checks that file, not
        the small wrapper under the core's name."""
        self.write("cores/mamearcade_libretro_android.so", b"wrapper")
        self.assertFails(self.run_guard(), "the shipped one is 7")
        self.write("cores/thimsy-real/mamearcade_libretro_android.so", SO)
        self.assertOk(self.run_guard())
        self.write("cores/thimsy-real/mamearcade_libretro_android.so", SO + b"x")
        self.assertFails(self.run_guard(), "the shipped one is %d" % (len(SO) + 1))

    def test_a_core_kept_from_the_base_only_warns(self):
        """ALLOW_BUNDLED_CORES=1 keeps the base's copy of a core whose pinned zip could not be downloaded
        (mods/10-update-emulators.sh passes it as --kept): that .so is never the lock's build, so its size
        warns and the build goes on. A stale lock line still fails."""
        self.write("cores/mamearcade_libretro_android.so", SO + b"base")
        self.assertFails(self.run_guard(), "the shipped one is %d" % (len(SO) + 4))
        proc = self.assertOk(self.run_guard("--kept", "mamearcade"))
        self.assertIn("arcade tables: warning: mame.tsv says the .so is %d bytes" % len(SO), proc.stderr)
        self.assertIn("ALLOW_BUNDLED_CORES", proc.stderr)
        self.assertFails(self.run_guard("--kept", ""), "the shipped one is")
        self.write("tables/mame.tsv", table("mamearcade", "c" * 64, len(SO)))
        self.assertFails(self.run_guard("--kept", "mamearcade"), "mame.tsv was made for mamearcade")
        warned = []
        self.assertEqual(["mame.tsv was made for mamearcade %s, but the lock ships %s" % ("c" * 64, "b" * 64)],
                         cat.problems(self.lock, self.tables, self.cores, None, {"mamearcade"}, warned))

    def test_a_core_the_image_does_not_ship_is_not_checked(self):
        self.write("tables/mame.tsv", table("mamearcade", "c" * 64, len(SO)))
        self.assertOk(self.run_guard("--shipped", "fbneo,snes9x"))
        self.assertFails(self.run_guard("--shipped", "fbneo,mamearcade"), "mame.tsv")

    def test_a_table_without_headers_fails(self):
        self.write("tables/bad.tsv", "sf2\t-\tstick\n")
        self.assertFails(self.run_guard(), "bad.tsv: no #core or #lockSha256 header")

    def test_remind_lists_the_changed_arcade_cores_and_never_fails(self):
        old = self.write("old.lock", "fbneo_libretro_android.so.zip  %s  u\n"
                                     "mamearcade_libretro_android.so.zip  %s  u\n" % ("a" * 64, "9" * 64))
        proc = self.assertOk(util.run_script("check_arcade_tables", self.lock, self.tables, "--remind", old))
        self.assertIn("mamearcade changed in the lock", proc.stdout)
        self.assertIn("merge.py mamearcade", proc.stdout)
        self.assertNotIn("fbneo changed", proc.stdout)

    def test_remind_names_the_tables_made_from_a_changed_cores_sources(self):
        """Plan §15.6: mame.tsv's names=fbneo marks were proven against FinalBurn Neo's source and
        fbneo.tsv; fbneo.tsv orders Thimsy's names by MAME's ports. A refresh of one core names both
        tables, FinalBurn Neo's first."""
        self.write("tables/fbneo.tsv", table("fbneo", "a" * 64, len(SO)))
        self.write("tables/mame2003_plus.tsv", table("mame2003_plus", "e" * 64, len(SO)))
        lock = self.write("new.lock", "fbneo_libretro_android.so.zip  %s  u\n"
                                      "mamearcade_libretro_android.so.zip  %s  u\n"
                                      "mame2003_plus_libretro_android.so.zip  %s  u\n" % ("b" * 64, "9" * 64, "e" * 64))
        old = self.write("old.lock", "fbneo_libretro_android.so.zip  %s  u\n"
                                     "mamearcade_libretro_android.so.zip  %s  u\n"
                                     "mame2003_plus_libretro_android.so.zip  %s  u\n" % ("a" * 64, "9" * 64, "e" * 64))
        lines = cat.remind(old, lock, self.tables)
        self.assertIn("fbneo changed in the lock", lines[0])
        self.assertTrue(any(x.startswith("regenerate mame.tsv too (fbneo changed: its names=fbneo marks") for x in lines))
        self.assertTrue(any(x.startswith("regenerate mame2003_plus.tsv too (fbneo changed") for x in lines))
        self.assertIn("in this order", lines[-1])
        # MAME alone: FinalBurn Neo's table (Thimsy's order) and MAME 2003-Plus's are named too.
        self.write("new.lock", "fbneo_libretro_android.so.zip  %s  u\n"
                               "mamearcade_libretro_android.so.zip  %s  u\n"
                               "mame2003_plus_libretro_android.so.zip  %s  u\n" % ("a" * 64, "8" * 64, "e" * 64))
        lines = cat.remind(old, lock, self.tables)
        self.assertTrue(lines[0].startswith("regenerate fbneo.tsv too (mamearcade changed"), lines)
        self.assertIn("mamearcade changed in the lock", lines[1])
        self.assertTrue(lines[2].startswith("regenerate mame2003_plus.tsv too (mamearcade changed"), lines)
        # Nothing changed: nothing to say.
        self.assertEqual([], cat.remind(old, old, self.tables))

    def test_the_build_and_the_refresh_call_it(self):
        build = util.slurp(os.path.join(util.MODS, "10-update-emulators.sh"), text=True)
        self.assertIn('scripts/check_arcade_tables.py" "$LOCK" "$MODS/buttonmap-arcade"', build)
        self.assertIn('--cores "$cores_dir" --shipped "$shipped_cores" --kept "$kept_list"', build)
        self.assertIn('    kept_cores+=("${core%_libretro_android.so}")\n', build)
        # Only the Nano base installs the tables (mods/51-buttonmap-arcade.sh).
        guard = build[build.index("# The drift guard"):]
        self.assertLess(guard.index("if is_nano_base \"$SYSTEM\"; then"), guard.index("check_arcade_tables.py"))
        # build_144.sh hands ALLOW_STALE, the guard's escape, to the Docker build.
        b144 = util.slurp(os.path.join(util.SCRIPTS, "build_144.sh"), text=True)
        self.assertIn(" ALLOW_BUNDLED_CORES ALLOW_STALE; do", b144)
        # After the cores are in place, before the payload is repacked.
        self.assertLess(build.index("check_arcade_tables.py"), build.index("tar_to_payload"))
        self.assertGreater(build.index("check_arcade_tables.py"), build.index('install -m 600 "$work/cores/$core" "$so"'))
        refresh = util.slurp(os.path.join(util.SCRIPTS, "refresh_cores.sh"), text=True)
        self.assertIn('--remind "$old_lock"', refresh)

    def test_the_committed_tables_are_the_locks(self):
        lock = os.path.join(util.MODS, "retroarch-cores.lock")
        self.assertEqual([], cat.problems(lock, os.path.join(util.MODS, "buttonmap-arcade")))
