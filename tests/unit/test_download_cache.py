"""The mods' downloads in the build cache: fetch_checked (scripts/modlib.sh), and the same rule in the two
scripts the Linux build runs alone (colorful_theme.sh, boot_sound.sh). curl is a shell function here."""
import hashlib
import unittest

from tests import util

BASH = util.find_bash()
# Serves $SERVED to curl's -o file; without it, writes half a file and fails as a cut connection does.
CURL = """curl() {
  local out; echo "$*" >>"$LOG"
  while (($#)); do [[ "$1" != -o ]] || out="$2"; shift; done
  [[ -n "$SERVED" ]] || { printf half >"$out"; return 18; }
  printf %s "$SERVED" >"$out"
}
"""
NEW = "this build's file"
FETCHES = {
    "fetch_checked": ("modlib.sh", 'fetch_checked "https://x/file" "$SHA" "$OUT"'),
    "colorful theme": ("colorful_theme.sh", 'colorful_theme_download "https://x/file" "$SHA" "$OUT"'),
    "boot sound": ("boot_sound.sh", 'BOOT_SOUND_SHA256="$SHA"; boot_sound_fetch "${OUT%/*}"'),
}


@unittest.skipUnless(BASH, "needs bash (on Windows, Git's)")
class DownloadCache(util.TestCase):
    def fetch(self, how, served, cached=None, partial=None):
        """(the run, the cache file's text or None, the number of downloads)"""
        script, call = FETCHES[how]
        sha = hashlib.sha256(NEW.encode()).hexdigest()
        folder = self.path(how).replace("\\", "/")
        util.rmtree(folder)
        out = f"{folder}/{sha}.mp3"
        log = self.write(f"{how}/log", "").replace("\\", "/")
        for path, text in ((out, cached), (out + ".partial", partial)):
            if text is not None:
                self.write(path[len(self.tmp) + 1:], text)
        proc = util.run([BASH, "-euo", "pipefail", "-c", 'source "$1"\n' + CURL + call, "-",
                         f"{util.SCRIPTS}/{script}".replace("\\", "/")],
                        env={"SHA": sha, "OUT": out, "LOG": log, "SERVED": served})
        self.assertFalse(proc.returncode == 0 and self.read(out + ".partial"), "a .partial is left")
        return proc, self.read(out), len(self.read(log).splitlines())

    def read(self, path):
        try:
            return util.slurp(path, text=True)
        except FileNotFoundError:
            return None

    def test_the_file_of_this_build_is_not_downloaded_again(self):
        for how in FETCHES:
            with self.subTest(how):
                proc, got, downloads = self.fetch(how, "", cached=NEW)
                self.assertOk(proc)
                self.assertEqual((got, downloads), (NEW, 0))

    def test_an_older_version_or_a_damaged_file_is_replaced(self):
        """RetroArch_aarch64.apk keeps its name when its version changes: the build stopped there once."""
        for how in FETCHES:
            with self.subTest(how):
                proc, got, downloads = self.fetch(how, NEW, cached="the last version")
                self.assertOk(proc)
                self.assertEqual((got, downloads), (NEW, 1))

    def test_a_stopped_builds_partial_is_not_used(self):
        for how in FETCHES:
            with self.subTest(how):
                proc, got, downloads = self.fetch(how, NEW, partial="half of it, longer than the whole file is")
                self.assertOk(proc)
                self.assertEqual((got, downloads), (NEW, 1))

    def test_a_wrong_or_cut_download_stops_the_build(self):
        """And leaves nothing the next build would take for the file."""
        for how in FETCHES:
            for served in ("<html>moved</html>", ""):
                with self.subTest(how, served=served):
                    proc, got, _ = self.fetch(how, served)
                    self.assertEqual(proc.returncode, 1, proc.stderr)
                    self.assertTrue(proc.stderr.strip())
                    self.assertIsNone(got)


if __name__ == "__main__":
    unittest.main()
