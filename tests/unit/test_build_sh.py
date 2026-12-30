"""scripts/build.sh: its own lines, run by bash with stand-ins for what they call. Each case is a build that
would end well with a wrong image, under a wrong name or commit, or leave the PC with a mount. No image,
sudo or Docker is needed."""
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys
import unittest

from tests import util
from tests.unit.test_dolphin import BASH, needs_bash

TEXT = util.slurp(os.path.join(util.SCRIPTS, "build.sh"), text=True)
SWITCHES = ("SYSTEM_IMG", "DOCK_FIX", "CHARGE_FIX", "COMPOSER_FIX", "REFRESH_CORES", "THIMSY_COMMIT", "THIMSY_RELEASE")


def lines(first, last):
    """build.sh from the line FIRST through the line LAST after it."""
    start = TEXT.index("\n" + first + "\n") + 1
    return TEXT[start:TEXT.index("\n" + last + "\n", start) + len(last) + 2]


@needs_bash
class BuildSh(util.TestCase):
    def bash(self, script, **env):
        unset = "".join("unset %s\n" % k for k in SWITCHES if k not in env)
        return util.run([BASH, "-c", "set -euo pipefail\n" + unset + script], env=env)

    def folder(self, *parts):
        return self.path(*parts).replace(os.sep, "/")


@unittest.skipUnless(shutil.which("git"), "needs git")
class Commit(BuildSh):
    """The commit the firmware names, and that the image is made from one state of the checkout."""

    COMMIT = lines("READS=(mods scripts ':!scripts/aosp' tools/crc16arc.c tools/android-games tools/dolphin-wii",
                   'sources="$(sources_sum)"')

    def setUp(self):
        super().setUp()
        for name, data in (("mods/05-a.sh", "a"), ("mods/retroarch-cores.lock", "old"), ("scripts/b.py", "b"),
                           ("tools/crc16arc.c", "c"), ("tools/hakux/build.sh", "h"), ("scripts/aosp/system.sh", "s"),
                           ("TODO.md", "t"), (".gitignore", "__pycache__/\n")):
            self.write("repo/" + name, data)
        self.git("init", "-q")
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "x")
        self.head = self.git("rev-parse", "HEAD").strip()

    def git(self, *args):
        return subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.com", "-C", self.path("repo"),
                               *args], check=True, capture_output=True, text=True).stdout

    def commit(self, root="repo", **env):
        proc = self.assertOk(self.bash(self.COMMIT + 'echo "[$THIMSY_COMMIT]$commit_note"\n', ROOT=self.folder(root),
                                       GIT_CEILING_DIRECTORIES=self.folder(), **env))
        return proc.stdout.strip()

    def test_the_commit_or_dirty(self):
        clean, dirty = "[%s]" % self.head[:7], "[%s-dirty]" % self.head[:7]
        self.assertEqual(self.commit(), clean)
        # Files the build does not read, or git ignores.
        self.write("repo/plan.md", "p")
        self.write("repo/scripts/__pycache__/b.pyc", "p")
        self.write("repo/tools/hakux/notes", "p")
        self.assertEqual(self.commit(), clean)
        # The cores' lock is rewritten after the commit is recorded.
        self.assertEqual(self.commit(REFRESH_CORES="1"), dirty)
        new = self.write("repo/mods/99-local.sh", "echo")
        self.assertEqual(self.commit(), dirty)
        os.unlink(new)
        self.write("repo/scripts/b.py", "edited")
        self.assertEqual(self.commit(), dirty)

    def test_a_given_commit(self):
        """THIMSY_COMMIT left in the shell from another build: the last line says what the checkout is at."""
        for given in (self.head[:7], self.head[:7] + "-dirty", self.head):
            self.assertEqual(self.commit(THIMSY_COMMIT=given), "[%s]" % given)
        note = " (THIMSY_COMMIT; the checkout is at %s)" % self.head[:7]
        for given in ("0" * 7 if self.head[:7] != "0" * 7 else "1" * 7, ""):
            self.assertEqual(self.commit(THIMSY_COMMIT=given), "[%s]%s" % (given, note))

    def test_without_git(self):
        self.write("plain/mods/05-a.sh", "a")
        self.assertEqual(self.commit("plain"), "[]")
        self.assertOk(self.changed("true", root="plain"))

    def changed(self, during, root="repo"):
        return self.bash(self.COMMIT + 'cd "$ROOT"\n' + during + "\nsame_sources\necho built\n", ROOT=self.folder(root),
                         GIT_CEILING_DIRECTORIES=self.folder())

    def test_a_checkout_that_changes_during_the_build(self):
        for during in ("echo x >mods/05-a.sh", "rm mods/05-a.sh", "echo x >mods/06-new.sh", "echo x >scripts/b.py",
                       "echo x >tools/crc16arc.c"):
            with self.subTest(during):
                self.assertFails(self.changed(during), "changed while the build ran")
                self.git("checkout", "-q", "--", ".")
                self.git("clean", "-q", "-f")
        for during in ("echo x >TODO.md", "echo new >mods/retroarch-cores.lock",
                       "mkdir -p scripts/__pycache__ && echo x >scripts/__pycache__/b.pyc",
                       "echo x >tools/hakux/build.sh", "echo x >scripts/aosp/system.sh"):
            with self.subTest(during):
                self.assertOk(self.changed(during))

    def test_while_the_package_is_packed_only_scripts_count(self):
        packing = lines("READS=(scripts ':!scripts/aosp')", 'sources="$(sources_sum)"')
        self.assertOk(self.changed(packing + "echo x >mods/05-a.sh; echo x >tools/crc16arc.c"))
        self.assertFails(self.changed(packing + "echo x >scripts/b.py"), "changed while the build ran")

    def test_every_tool_the_build_reads_counts(self):
        """The tools/ paths in build.sh, the mods and the scripts they call are all in READS."""
        todo = [os.path.join(util.SCRIPTS, "build.sh"), *glob.glob(os.path.join(util.ROOT, "mods", "*.sh"))]
        seen, tools = set(), set()
        while todo:
            path = todo.pop()
            if path in seen or not os.path.isfile(path):
                continue
            seen.add(path)
            code = re.sub(r"(?m)^\s*#.*$", "", util.slurp(path, text=True))
            todo += [os.path.join(util.SCRIPTS, name) for name in re.findall(r"/scripts/(\w+\.(?:sh|py))", code)]
            tools |= set(re.findall(r"(?:\.\.|\$ROOT)/tools/([\w./-]*\w)", code))
        self.assertIn("android-games", tools)
        reads = re.search(r"\nREADS=\((mods .*?)\)\n", TEXT, re.S).group(1).split()
        listed = [r[len("tools/"):] for r in reads if r.startswith("tools/")]
        self.assertEqual([t for t in sorted(tools) if not any(t == r or t.startswith(r + "/") for r in listed)], [])
        for r in listed:
            self.assertTrue(os.path.exists(os.path.join(util.ROOT, "tools", r)), r)

    def test_checked_after_the_mods_and_before_the_name(self):
        self.assertIn('"$WORK/cache"\ndone\nsame_sources\n', TEXT)
        self.assertEqual(TEXT.count("\nsame_sources\n"), 2)


class Name(BuildSh):
    # From the fixes' defaults to the name; DOCK_FIX's own check comes before them.
    FIXES = 'DOCK_FIX="${DOCK_FIX:-1}"\n' + lines("FIX_DEFAULT=0", '  echo "not the release\'s set of fixes: '
                                                  '$THIMSY_BUILD_VERSION" >&2') + "fi\n"

    def test_another_set_of_fixes_has_its_own_name(self):
        for system, env, want in (
                ("s.img", {}, "1.0a"), ("", {}, "1.0"),
                ("s.img", {"DOCK_FIX": "1", "CHARGE_FIX": "1", "COMPOSER_FIX": "1"}, "1.0a"),
                ("", {"CHARGE_FIX": "0", "COMPOSER_FIX": "0"}, "1.0"),
                ("s.img", {"DOCK_FIX": "0"}, "1.0a_DOCK0"), ("s.img", {"CHARGE_FIX": "0"}, "1.0a_CHARGE0"),
                ("s.img", {"COMPOSER_FIX": "ct4k"}, "1.0a_COMPOSERCT4K"),
                ("s.img", {"COMPOSER_FIX": "0", "CHARGE_FIX": "0"}, "1.0a_CHARGE0_COMPOSER0"),
                ("", {"CHARGE_FIX": "1", "COMPOSER_FIX": "1"}, "1.0_CHARGE1_COMPOSER1")):
            with self.subTest(system=system, **env):
                version = "1.0a" if system else "1.0"
                proc = self.bash('VARIANT=""\nTHIMSY_BUILD_VERSION="Thimsy_OS_v$VERSION"\n' + self.FIXES +
                                 'echo "$VERSION$VARIANT $THIMSY_BUILD_VERSION"\n', SYSTEM_IMG=system, VERSION=version, **env)
                self.assertEqual(self.assertOk(proc).stdout, "%s Thimsy_OS_v%s\n" % (want, want))
        self.assertLess(TEXT.index('fixes+="_DOCK0"'), TEXT.index('pac="$OUT/RG_Cube_Thimsy_OS_v$VERSION$VARIANT.pac"'))


class SystemImage(BuildSh):
    """A system image that lost something on its way to the build is refused, not padded and repaired."""

    STEP = lines('  cp "$SYSTEM_IMG" "$system"', '  truncate -s "$size" "$system"')
    IMAGE = b"filesystem" * 800 + b"footer"

    def copy(self, data=IMAGE, manifest=None):
        """The step on an image of DATA whose filesystem is 8000 bytes, and MANIFEST beside it."""
        self.write("aosp/system.img", data)
        if manifest:
            self.write("aosp/manifest.txt", manifest)
        fake = "dumpe2fs() { printf 'Reserved block count:     9\\nBlock count:              80\\nBlock size:               100\\n'; }\n"
        proc = self.bash(fake + self.STEP, SYSTEM_IMG=self.folder("aosp/system.img"), system=self.folder("system_a.img"),
                         size="9000", manifest=self.folder("aosp/manifest.txt"))
        return proc, util.slurp(self.path("system_a.img"))

    def test_whole(self):
        sha = hashlib.sha256(self.IMAGE).hexdigest()
        for manifest in (None, "base 0bc531e2d\npatch %s\nsystem.img %s\n" % ("0" * 64, sha), "vendor.img %s\n" % ("0" * 64)):
            proc, made = self.copy(manifest=manifest)
            self.assertOk(proc)
            self.assertEqual(made, self.IMAGE.ljust(9000, b"\0"))

    def test_cut_short(self):
        proc, made = self.copy(self.IMAGE[:7000])
        self.assertFails(proc, "system.img is cut short: its filesystem has 8000 bytes")
        self.assertEqual(len(made), 7000)

    def test_not_the_manifests_image(self):
        sha = hashlib.sha256(self.IMAGE).hexdigest()
        damaged = self.IMAGE[:5000] + b"?" + self.IMAGE[5001:]
        proc, _ = self.copy(damaged, "system.img %s\n" % sha)
        self.assertFails(proc, "is not the image", "manifest.txt names")

    def test_a_base_the_mods_do_not_know(self):
        """Without apps.list Nano's mods would skip and the build would still end well."""
        step = lines('[[ -z "${SYSTEM_IMG:-}" || -f "$mnt/system/etc/gammaos/apps.list" ]] ||',
                     '  { echo "$SYSTEM_IMG has no /system/etc/gammaos/apps.list: it is no system the mods know" >&2; exit 1; }')
        self.assertLess(TEXT.index(step), TEXT.index('for mod in "$ROOT"/mods/*.sh; do\n  echo'))
        self.write("mnt/system/build.prop", "x\n")
        self.assertOk(self.bash(step, mnt=self.folder("mnt")))      # the 1.2 release's own system
        self.assertFails(self.bash(step, mnt=self.folder("mnt"), SYSTEM_IMG="new.img"), "no system the mods know")
        self.write("mnt/system/etc/gammaos/apps.list", "")
        self.assertOk(self.bash(step, mnt=self.folder("mnt"), SYSTEM_IMG="new.img"))

    def test_compiled_with_another_patch(self):
        """The checkout moved to a newer patch, and SYSTEM_IMG is still the earlier compile."""
        step = lines('  manifest="$(dirname "$SYSTEM_IMG")/manifest.txt"', "  fi")
        self.assertLess(TEXT.index(step), TEXT.index("\nsudo -v\n"))
        self.write("repo/tools/nano-tree/patch_series.sh",
                   util.slurp(os.path.join(util.ROOT, "tools/nano-tree/patch_series.sh"), text=True))
        self.write("repo/patches/thimsy/series", "0001-a.patch\n0002-b.patch\n")
        self.write("repo/patches/thimsy/0001-a.patch", b"one\n")
        self.write("repo/patches/thimsy/0002-b.patch", b"two\n")
        env = {"ROOT": self.folder("repo"), "SYSTEM_IMG": self.folder("aosp/system.img")}
        self.assertOk(self.bash(step, **env))
        for manifest, good in (("patch %s\n" % hashlib.sha256(b"one\ntwo\n").hexdigest(), True),
                               ("system.img %s\n" % ("0" * 64), True), ("patch %s\n" % ("0" * 64), False)):
            self.write("aosp/manifest.txt", "base 0bc531e2d\n" + manifest)
            with self.subTest(manifest):
                proc = self.bash(step, **env)
                if good:
                    self.assertOk(proc)
                else:
                    self.assertFails(proc, "another version of the Thimsy patch")


class Cleanup(BuildSh):
    CLEANUP = lines("cleanup() {", "trap cleanup EXIT")
    # The mount goes at the umount numbered FREE_AT; before, a program still holds it.
    FAKES = ("tries=0\nmountpoint() { ((tries < FREE_AT)); }\n"
             "sudo() { echo \"$*\"; tries=$((tries + 1)); ((tries >= FREE_AT)); }\n"
             "sleep() { :; }\nwait_for_loop() { echo waited; }\nkill() { :; }\nkeepalive=0\n")

    def stopped(self, free_at, mounted="1", partial=""):
        return self.bash(self.FAKES + self.CLEANUP + "exit 7\n", FREE_AT=str(free_at), mnt="M", mounted=mounted,
                         partial=partial)

    def test_unmounts_when_the_last_program_has_let_go(self):
        proc = self.stopped(3)
        self.assertEqual((proc.returncode, proc.stdout), (7, "umount M\n" * 3 + "waited\n"))
        # A mount that failed left nothing to unmount.
        self.assertEqual(self.stopped(0).stdout, "waited\n")
        self.assertEqual(self.stopped(3, mounted="").stdout, "")
        self.assertIn('\nmounted=1\nsudo mount -o loop="$loopdev"', TEXT)

    def test_says_what_stays_mounted(self):
        proc = self.stopped(1000)
        self.assertEqual(proc.returncode, 7)
        self.assertNotIn("waited", proc.stdout)
        self.assertIn("before the next build: sudo umount M", proc.stderr)

    def test_a_failed_builds_package_goes_and_the_last_one_stays(self):
        pac = self.write("out/a.pac", "last")
        self.write("out/a.pac.partial", "half")
        self.assertEqual(self.stopped(0, mounted="", partial=self.folder("out/a.pac.partial")).returncode, 7)
        self.assertEqual(os.listdir(self.path("out")), ["a.pac"])
        self.assertEqual(util.slurp(pac), b"last")
        self.assertIn('\npartial="$pac.partial"\ncp "$base_pac" "$pac.partial"\n', TEXT)


class Finish(BuildSh):
    END = TEXT[TEXT.rindex("\nsame_sources\n") + 1:]

    def finish(self, fakes="", same="0", **env):
        """The last lines, with build.sh's own clean-up; python3 is this one, so the flush is a real one."""
        self.write("out/a.pac", "last")
        self.write("out/a.pac.partial", "new")
        before = ('python3() { "$PY" "$@"; }\nkill() { :; }\nkeepalive=0\nmounted=""\ncommit_note=""\n'
                  'partial="$pac.partial"\nsame_sources() { return %s; }\n' % same)
        return self.bash(before + Cleanup.CLEANUP + fakes + self.END, pac=self.folder("out/a.pac"),
                         super=self.folder("super"), system=self.folder("system"), PY=sys.executable.replace(os.sep, "/"),
                         THIMSY_BUILD_VERSION="Thimsy_OS_v1.0a", **env)

    def out(self):
        return {name: util.slurp(self.path("out", name)) for name in os.listdir(self.path("out"))}

    def test_the_last_line_says_what_was_built(self):
        proc = self.finish(THIMSY_RELEASE="test 58", THIMSY_COMMIT="373a8f8")
        self.assertTrue(self.assertOk(proc).stdout.endswith("a.pac: Thimsy_OS_v1.0a, release test 58, commit 373a8f8\n"))
        self.assertEqual(self.out(), {"a.pac": b"new"})
        self.assertIn("release (none), commit (none)", self.finish().stdout)

    def test_a_finished_package_that_gets_no_name_stays(self):
        """The disk did not take it, or a flash tool still has the last .pac open (Windows)."""
        for fakes, why in (("python3() { return 1; }\n", "the disk did not confirm it"),
                           ("mv() { return 1; }\n", "can't be replaced")):
            with self.subTest(why):
                proc = self.finish(fakes)
                self.assertFails(proc, "the package is finished, but", why, "a.pac.partial: rename it to a.pac")
                self.assertNotIn("built ", proc.stdout)
                self.assertEqual(self.out(), {"a.pac": b"last", "a.pac.partial": b"new"})

    @unittest.skipUnless(os.name == "nt", "only Windows keeps an open file's name")
    def test_the_last_package_is_open(self):
        self.write("out/a.pac", "last")
        script = lines("unnamed() {", "}") + TEXT[TEXT.index('\nmv "$pac.partial" "$pac"') + 1:]
        self.write("out/a.pac.partial", "new")
        with open(self.path("out/a.pac"), "rb"):
            proc = self.bash(script, pac=self.folder("out/a.pac"))
        self.assertFails(proc, "can't be replaced (does a program have it open?)")
        self.assertEqual(self.out(), {"a.pac": b"last", "a.pac.partial": b"new"})

    def test_a_package_of_two_states_goes(self):
        self.assertNotEqual(self.finish(same="1").returncode, 0)
        self.assertEqual(self.out(), {"a.pac": b"last"})


if __name__ == "__main__":
    unittest.main()
