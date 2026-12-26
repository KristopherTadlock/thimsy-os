# SPDX-License-Identifier: MIT
"""linux/tools/ss_creds.py, its call in linux/build.sh and the hook in
package/thimsy-nano/thimsy-nano.mk: the ScreenScraper developer credentials of a
Linux image (decision OA-59; IMPLEMENTATION.md R14).

Every test uses fake credentials written to a temporary directory, with a copy
of nano/gen_ss_creds.py in a temporary "repository": nothing here reads, names
or looks for the real keys/screenscraper_dev.local.txt, and nothing runs
Buildroot. The hook's recipe is run with a POSIX shell where there is one (Git
Bash on Windows) and skipped elsewhere.

    py -3.12 -I -m unittest discover -s tests -t . -p test_ss_creds.py   (from linux/)
"""
from __future__ import annotations

import fnmatch
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
sys.path.insert(0, str(LINUX / "tools"))

import check_rcs  # noqa: E402
import ss_creds  # noqa: E402

SHELLS = check_rcs.find_shells()
GIT = shutil.which("git")
GENERATOR = REPO / "nano" / "gen_ss_creds.py"
NANO_MK = LINUX / "package" / "thimsy-nano" / "thimsy-nano.mk"
BUILD_SH = LINUX / "build.sh"

# Fake values only. Long and distinctive, so a leak of either is easy to find.
FAKE_ID = "fake-devid-QZX7k2"
FAKE_PW = "fake-devpw-Wm93pLr"
CREDS_TEXT = "# test only\ndevid=%s\ndevpassword=%s\n" % (FAKE_ID, FAKE_PW)

# The names a credential file goes by: Android's, the fork's keys/ copy and the
# generated header (nano/.gitignore, the repository's /keys/).
CRED_PATTERNS = ("*screenscraper_dev*", "*.local.txt", "NanoScraperDevCreds.gen.h", "*ss_creds*.txt")


def arrays(text):
    """{name: bytes} of the header's static const unsigned char arrays."""
    out = {}
    for name, body in re.findall(r"static const unsigned char (\w+)\[\] = \{ ([^}]*) \};", text):
        vals = [v.strip() for v in body.split(",") if v.strip()]
        out[name] = bytes(int(v, 16) for v in vals if v.startswith("0x"))
    return out


def deobfuscate(a, one, two):
    x = a[one] + a[two]
    key = a["kNanoSsKey"]
    return bytes(x[i] ^ key[i % len(key)] for i in range(len(x))).decode("utf-8")


def files_under(top):
    return [Path(d) / f for d, _, fs in os.walk(str(top)) for f in fs]


@unittest.skipUnless(GENERATOR.is_file(), "no nano/gen_ss_creds.py in this checkout")
class Prepare(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-ss-creds-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        # A fake repository: the real generator, and a consumer it would touch.
        self.repo = self.dir / "repo"
        (self.repo / "nano").mkdir(parents=True)
        shutil.copy2(str(GENERATOR), str(self.repo / "nano" / "gen_ss_creds.py"))
        self.consumer = self.repo / "nano" / "NanoScrapeQueue.cpp"
        self.consumer.write_text('#include "NanoScraperDevCreds.h"\n')
        old = time.time() - 3600
        os.utime(str(self.consumer), (old, old))
        self.consumer_mtime = self.consumer.stat().st_mtime
        self.secrets = self.dir / "outside"
        (self.secrets).mkdir()
        self.creds = self.secrets / "screenscraper_dev.local.txt"
        self.out = self.dir / "build" / "thimsy-secrets" / ss_creds.HEADER

    def write_creds(self, text=CREDS_TEXT, path=None):
        path = path or self.creds
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def prepare(self, **kw):
        kw.setdefault("environ", {})
        return ss_creds.prepare(str(self.repo), str(self.out), **kw)

    # -- with credentials ------------------------------------------------------

    def test_header_is_generated_obfuscated(self):
        self.write_creds()
        self.assertEqual(self.prepare(creds=str(self.creds)), "present")
        text = self.out.read_text(encoding="utf-8")
        self.assertIn("#define NANO_SS_HAVE_DEV_CREDS 1", text)
        for v in (FAKE_ID, FAKE_PW):
            self.assertNotIn(v, text)
            self.assertNotIn(v.encode("utf-8").hex(), text.replace("0x", "").replace(", ", ""))
        raw = self.out.read_bytes()
        for v in (FAKE_ID, FAKE_PW):
            self.assertNotIn(v.encode("utf-8"), raw)
        a = arrays(text)
        self.assertEqual(deobfuscate(a, "kNanoSsID1", "kNanoSsID2"), FAKE_ID)
        self.assertEqual(deobfuscate(a, "kNanoSsPW1", "kNanoSsPW2"), FAKE_PW)
        if os.name != "nt":
            self.assertEqual(self.out.stat().st_mode & 0o777, 0o600)
            self.assertEqual(self.out.parent.stat().st_mode & 0o777, 0o700)

    def test_softname_is_thimsy_os_unless_the_file_names_one(self):
        self.write_creds()
        self.prepare(creds=str(self.creds))
        self.assertIn('#define NANO_SS_SOFTNAME "thimsy-os"', self.out.read_text(encoding="utf-8"))
        self.write_creds(CREDS_TEXT + "softname=other-name\n")
        os.utime(str(self.creds), (time.time() + 5, time.time() + 5))
        self.prepare(creds=str(self.creds))
        self.assertIn('#define NANO_SS_SOFTNAME "other-name"', self.out.read_text(encoding="utf-8"))

    def test_raw_file_is_never_copied(self):
        self.write_creds()
        self.prepare(creds=str(self.creds))
        for p in files_under(self.dir):
            if p == self.creds:
                continue
            data = p.read_bytes()
            for v in (FAKE_ID, FAKE_PW):
                self.assertNotIn(v.encode("utf-8"), data, "%s holds a fake credential" % p)
            self.assertNotEqual(p.name, self.creds.name, "%s is a copy of the raw file" % p)
        made = sorted(p.relative_to(self.dir).as_posix() for p in files_under(self.dir))
        self.assertEqual(made, ["build/thimsy-secrets/" + ss_creds.HEADER,
                                "build/thimsy-secrets/" + ss_creds.HEADER + ".inputs",
                                "outside/screenscraper_dev.local.txt",
                                "repo/nano/NanoScrapeQueue.cpp",
                                "repo/nano/gen_ss_creds.py"])

    def test_generator_writes_nothing_into_nano(self):
        self.write_creds()
        self.prepare(creds=str(self.creds))
        self.assertEqual(sorted(p.name for p in (self.repo / "nano").iterdir()),
                         ["NanoScrapeQueue.cpp", "gen_ss_creds.py"])
        self.assertEqual(self.consumer.stat().st_mtime, self.consumer_mtime)

    def test_no_bytecode_in_nano_without_dash_b(self):
        # build.sh runs the tool without -B: loading the generator must still write no __pycache__ there.
        self.write_creds()
        env = dict(os.environ)
        env.pop("PYTHONDONTWRITEBYTECODE", None)
        r = subprocess.run([sys.executable, str(LINUX / "tools" / "ss_creds.py"), "prepare",
                            "--repo", str(self.repo), "--out", str(self.out), "--creds", str(self.creds)],
                           capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertFalse((self.repo / "nano" / "__pycache__").exists())

    def test_environment_names_the_file(self):
        self.write_creds()
        self.assertEqual(self.prepare(environ={ss_creds.ENV: str(self.creds)}), "present")
        self.assertTrue(self.out.is_file())

    def test_default_is_keys_in_the_repository(self):
        self.write_creds(path=self.repo / "keys" / "screenscraper_dev.local.txt")
        self.assertEqual(self.prepare(), "present")

    def test_kept_while_current_and_made_again_when_the_file_changes(self):
        self.write_creds()
        self.prepare(creds=str(self.creds))
        first = self.out.read_bytes()
        self.prepare(creds=str(self.creds))
        self.assertEqual(self.out.read_bytes(), first, "a current header keeps its key")
        later = time.time() + 10
        os.utime(str(self.creds), (later, later))
        self.prepare(creds=str(self.creds))
        self.assertEqual(self.out.read_bytes(), first, "a touched but unchanged file keeps the header")
        self.out.write_bytes(first[:len(first) // 2])
        self.prepare(creds=str(self.creds))
        self.assertIn(b"NANO_SS_HAVE_DEV_CREDS", self.out.read_bytes(), "a header cut short is made again")
        self.write_creds(CREDS_TEXT.replace(FAKE_PW, FAKE_PW + "x"))
        self.prepare(creds=str(self.creds))
        self.assertNotEqual(self.out.read_bytes(), first, "a changed credentials file makes a new header")
        second = self.out.read_bytes()
        other = self.write_creds(path=self.dir / "elsewhere" / "creds.txt")
        old = time.time() - 3600
        os.utime(str(other), (old, old))
        self.prepare(creds=str(other))
        self.assertNotEqual(self.out.read_bytes(), second, "another credentials file, even an older one, makes a new header")
        side = (self.out.parent / (self.out.name + ".inputs")).read_text(encoding="ascii")
        for v in (FAKE_ID, FAKE_PW):
            self.assertNotIn(v, side, "the stamp holds only a hash")

    def test_incomplete_file_fails_without_a_header(self):
        self.write_creds("devid=%s\n" % FAKE_ID)
        with self.assertRaises(ss_creds.CredsError) as cm:
            self.prepare(creds=str(self.creds))
        self.assertEqual(cm.exception.code, 1)
        self.assertNotIn(FAKE_ID, str(cm.exception))
        self.assertFalse(self.out.exists())
        self.assertEqual([p.name for p in self.out.parent.iterdir()], [], "no temporary left behind")

    def test_file_saved_with_a_byte_order_mark(self):
        # Windows PowerShell's "-Encoding utf8" and some editors start the file with one.
        self.write_creds("\ufeffdevid=%s\ndevpassword=%s\n" % (FAKE_ID, FAKE_PW))
        self.assertEqual(self.prepare(creds=str(self.creds)), "present")
        a = arrays(self.out.read_text(encoding="utf-8"))
        self.assertEqual(deobfuscate(a, "kNanoSsID1", "kNanoSsID2"), FAKE_ID)
        self.assertEqual(deobfuscate(a, "kNanoSsPW1", "kNanoSsPW2"), FAKE_PW)

    def test_android_run_touches_the_file_that_uses_the_header(self):
        # Android's build has no hook: the generator, run in nano/ by hand, touches the sources that
        # include the header, or a tree built before without one keeps its object without credentials.
        nano = self.repo / "nano"
        old = time.time() - 3600
        for name in ("NanoScrapeQueue.cpp", "NanoMenuScraper.cpp"):
            shutil.copyfile(str(REPO / "nano" / name), str(nano / name))
            os.utime(str(nano / name), (old, old))
        self.write_creds(path=nano / "screenscraper_dev.local.txt")
        r = subprocess.run([sys.executable, "-B", str(nano / "gen_ss_creds.py")], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue((nano / ss_creds.HEADER).is_file())
        self.assertGreater((nano / "NanoScrapeQueue.cpp").stat().st_mtime, old + 1)
        self.assertLess((nano / "NanoMenuScraper.cpp").stat().st_mtime, old + 1, "it does not include it")
        for v in (FAKE_ID, FAKE_PW):
            self.assertNotIn(v, r.stdout + r.stderr)

    # -- without credentials ---------------------------------------------------

    def test_absent_builds_without_and_removes_an_old_header(self):
        self.assertEqual(self.prepare(), "absent")
        self.assertFalse(self.out.exists())
        self.write_creds()
        self.prepare(creds=str(self.creds))
        self.assertTrue(self.out.exists())
        self.assertEqual(self.prepare(), "absent")
        self.assertFalse(self.out.exists())

    def test_a_named_file_that_does_not_exist_is_an_error(self):
        missing = str(self.secrets / "nope.txt")
        for kw in ({"creds": missing}, {"environ": {ss_creds.ENV: missing}}):
            with self.subTest(kw=list(kw)):
                with self.assertRaises(ss_creds.CredsError) as cm:
                    self.prepare(**kw)
                self.assertEqual(cm.exception.code, 2)

    def test_main_prints_the_state_only(self):
        import contextlib
        import io
        self.write_creds()
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = ss_creds.main(["prepare", "--repo", str(self.repo), "--out", str(self.out),
                                  "--creds", str(self.creds)])
        self.assertEqual(code, 0)
        self.assertEqual(out.getvalue(), "ss-creds: present\n")
        for v in (FAKE_ID, FAKE_PW):
            self.assertNotIn(v, out.getvalue() + err.getvalue())

    # -- where the header may go -----------------------------------------------

    def test_out_refused_in_the_sources_and_packed_directories(self):
        self.write_creds()
        bad = [self.repo / "nano" / ss_creds.HEADER, self.repo / "linux" / ss_creds.HEADER,
               self.repo / "keys" / ss_creds.HEADER]
        for out in bad:
            with self.subTest(out=out.relative_to(self.dir).as_posix()):
                with self.assertRaises(ss_creds.CredsError) as cm:
                    ss_creds.prepare(str(self.repo), str(out), creds=str(self.creds), environ={})
                self.assertEqual(cm.exception.code, 2)
        dl = self.dir / "build" / "dl"
        with self.assertRaises(ss_creds.CredsError):
            ss_creds.prepare(str(self.repo), str(dl / "thimsy-src" / ss_creds.HEADER),
                             creds=str(self.creds), not_under=[str(dl)], environ={})
        with self.assertRaises(ss_creds.CredsError):
            ss_creds.prepare(str(self.repo), str(self.dir / "x.h"), creds=str(self.creds), environ={})
        self.assertEqual([p.name for p in (self.repo / "nano").iterdir() if p.name == ss_creds.HEADER], [])

    @unittest.skipIf(GIT is None, "needs git")
    def test_out_inside_the_repository_only_where_git_ignores_it(self):
        self.write_creds()
        subprocess.run([GIT, "init", "-q", str(self.repo)], check=True)
        (self.repo / ".gitignore").write_text("/work/\n")
        ok = self.repo / "work" / "linux" / "build" / "thimsy-secrets" / ss_creds.HEADER
        self.assertEqual(ss_creds.prepare(str(self.repo), str(ok), creds=str(self.creds), environ={}),
                         "present")
        with self.assertRaises(ss_creds.CredsError) as cm:
            ss_creds.prepare(str(self.repo), str(self.repo / "out" / ss_creds.HEADER),
                             creds=str(self.creds), environ={})
        self.assertIn("not ignored", str(cm.exception))


class Hook(unittest.TestCase):
    """thimsy-nano.mk copies the header into the extracted source, nowhere else."""

    @classmethod
    def setUpClass(cls):
        cls.mk = NANO_MK.read_text(encoding="utf-8")
        m = re.search(r"^define THIMSY_NANO_SS_CREDS\n(.*?)^endef", cls.mk, re.M | re.S)
        cls.recipe = m.group(1) if m else ""

    def test_registered_before_configure(self):
        self.assertTrue(self.recipe, "no THIMSY_NANO_SS_CREDS hook")
        self.assertIn("THIMSY_NANO_PRE_CONFIGURE_HOOKS += THIMSY_NANO_SS_CREDS", self.mk)

    def test_writes_only_the_source_directory(self):
        for bad in ("TARGET_DIR", "STAGING_DIR", "BINARIES_DIR", "DL_DIR", "THIMSY_SRC_DIR",
                    "screenscraper_dev", ".local.txt"):
            self.assertNotIn(bad, self.recipe)
        self.assertIn("$(@D)/NanoScraperDevCreds.gen.h", self.recipe)

    def test_not_in_the_source_or_licence_files(self):
        for line in self.mk.splitlines():
            if re.match(r"THIMSY_NANO_(SOURCE|SITE|LICENSE_FILES|EXTRA_DOWNLOADS)\b", line):
                self.assertNotIn("DevCreds", line)
                self.assertNotIn("secrets", line)

    def expand(self, src, header):
        text = self.recipe.replace("$(@D)", src.as_posix())
        text = text.replace("$(THIMSY_NANO_SS_CREDS_H)", header.as_posix() if header else "")
        text = re.sub(r"\$\(if ([^,]*),([^)]*)\)", lambda m: m.group(2) if m.group(1).strip() else "", text)
        self.assertNotIn("$(", text)
        return "\n".join(line.strip() for line in text.splitlines() if line.strip())

    @unittest.skipUnless(SHELLS and (REPO / "nano" / "NanoScraperDevCreds.h").is_file(),
                         "needs a POSIX shell and nano/")
    def test_recipe_copies_and_removes(self):
        d = Path(tempfile.mkdtemp(prefix="thimsy-ss-hook-"))
        self.addCleanup(shutil.rmtree, str(d), True)
        src = d / "build" / "thimsy-nano-abc"
        src.mkdir(parents=True)
        consumer = src / "NanoScrapeQueue.cpp"
        consumer.write_text('#include "NanoScraperDevCreds.h"\n')
        (src / "Other.cpp").write_text("// none\n")
        wrapper = src / "NanoScraperDevCreds.h"
        shutil.copyfile(str(REPO / "nano" / wrapper.name), str(wrapper))
        plain = wrapper.read_bytes()
        old = time.time() - 3600
        for p in (consumer, src / "Other.cpp"):
            os.utime(str(p), (old, old))
        header = d / "secrets" / ss_creds.HEADER
        header.parent.mkdir()
        header.write_text("#define NANO_SS_HAVE_DEV_CREDS 1\n")

        def run(h):
            r = subprocess.run(SHELLS[0] + ["-euc", self.expand(src, h)], stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, universal_newlines=True, timeout=60)
            self.assertEqual(r.returncode, 0, r.stderr)

        run(header)
        self.assertEqual((src / ss_creds.HEADER).read_bytes(), header.read_bytes())
        self.assertGreater(consumer.stat().st_mtime, old + 1, "the consumer is touched")
        self.assertLess((src / "Other.cpp").stat().st_mtime, old + 1)
        # ccache answers with an object made without credentials as long as every file that build read
        # is unchanged, and a header that was missing then is none of them: one it did read must differ.
        marked = wrapper.read_bytes()
        self.assertNotEqual(marked, plain, "ccache would give the object without credentials")
        run(header)
        self.assertEqual(wrapper.read_bytes(), marked, "the same source each time")
        run(None)
        self.assertEqual(wrapper.read_bytes(), plain)
        self.assertFalse((src / ss_creds.HEADER).exists(), "a build without credentials removes the copy")


class BuildScript(unittest.TestCase):
    """build.sh prepares the header off the packed directories and passes it only when there is one."""

    @classmethod
    def setUpClass(cls):
        cls.text = BUILD_SH.read_text(encoding="utf-8")

    def test_prepare_is_called_with_the_packed_directories_refused(self):
        calls = re.findall(r'tools/ss_creds\.py" prepare (.*?)(?<!\\)\n', self.text, re.S)
        self.assertEqual(len(calls), 1, calls)
        call = calls[0]
        self.assertIn('--out "$BUILD_DIR/$SS_DIR/$SS_HEADER"', call)
        self.assertIn('--not-under "$DL"', call)
        self.assertIn('--not-under "$WORK/images"', call)
        self.assertNotIn("--creds", call, "the file comes from $THIMSY_SS_CREDS or keys/")

    def test_prepared_after_the_tarballs_and_before_docker(self):
        prep = self.text.index('tools/ss_creds.py" prepare')
        for packed in ("archive thimsy-nano nano nano", 'gzip -9n >"$SRC/nano-assets-$SHA.tar.gz"',
                       '-o "$IMAGES/thimsy-os-$TAG-source.tar.gz" HEAD'):
            self.assertLess(self.text.index(packed), prep, packed)
        self.assertLess(prep, self.text.index("docker run"))

    def test_nano_tarball_is_still_tracked_files_only(self):
        self.assertIn('git -C "$REPO" archive --format=tar.gz --prefix="$2-$SHA/" \\\n'
                      '    -o "$SRC/$2-$SHA.tar.gz" "HEAD:$3"', self.text)

    def test_header_passed_only_when_there_is_one(self):
        self.assertIn('SS_CREDS_H=""', self.text)
        self.assertIn('${SS_CREDS_H:+THIMSY_NANO_SS_CREDS_H="$SS_CREDS_H"}', self.text)
        self.assertIn('[ ! -f "$BUILD_DIR/$SS_DIR/$SS_HEADER" ] || SS_CREDS_H="/build/$SS_DIR/$SS_HEADER"',
                      self.text)
        self.assertEqual(self.text.count('-v "$BUILD_DIR":/build'), 1)

    def test_container_reconfigures_nano_when_the_header_changes(self):
        self.assertIn('nb="$O/build/thimsy-nano-$THIMSY_GIT_SHA"', self.text)
        self.assertIn('rm -f "$nb/.stamp_configured" "$nb/.stamp_built" "$nb"/.stamp_*installed', self.text)

    def test_dry_run_step_names_no_secret(self):
        step = [line for line in self.text.splitlines() if line.startswith("step creds ")]
        self.assertEqual(len(step), 1)
        self.assertNotIn("$SS_CREDS_H", step[0])


@unittest.skipIf(GIT is None, "needs git")
class Repository(unittest.TestCase):
    """No tracked file is a credential file, and the places one lives are ignored."""

    def git(self, *args):
        return subprocess.run([GIT, "-C", str(REPO)] + list(args), stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, universal_newlines=True, timeout=60)

    def test_no_tracked_file_matches_a_credential_name(self):
        r = self.git("ls-files", "-z")
        if r.returncode != 0:
            self.skipTest("not a git checkout")
        tracked = [p for p in r.stdout.split("\0") if p]
        bad = [p for p in tracked
               if any(fnmatch.fnmatch(p.rsplit("/", 1)[-1], pat) for pat in CRED_PATTERNS)
               or p.startswith("keys/")]
        self.assertEqual(bad, [])

    def test_credential_places_are_ignored(self):
        paths = ["keys/screenscraper_dev.local.txt", "nano/screenscraper_dev.local.txt",
                 "nano/NanoScraperDevCreds.gen.h",
                 "work/linux/build/thimsy-secrets/NanoScraperDevCreds.gen.h"]
        r = self.git("check-ignore", "--no-index", *paths)
        if r.returncode not in (0, 1):
            self.skipTest("not a git checkout")
        self.assertEqual(sorted(r.stdout.split()), sorted(paths))


if __name__ == "__main__":
    unittest.main()
