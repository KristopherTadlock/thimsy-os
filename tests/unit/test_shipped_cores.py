"""The RetroArch cores taken from a Thimsy image when the buildbot no longer has the locked nightlies
(scripts/shipped_cores.sh, shipped_copy in mods/10-update-emulators.sh)."""
import hashlib
import os
import shutil
import subprocess
import tarfile
import tempfile
import unittest
import zipfile

from tests import util

RA = "data/data/com.retroarch.aarch64"


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def mod_function():
    text = util.slurp(f"{util.MODS}/10-update-emulators.sh", text=True)
    start = text.index("shipped_copy() {")
    return text[start:text.index("\n}\n", start) + 3]


@unittest.skipUnless(shutil.which("zstd"), "no zstd")
class ShippedCores(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.root = f"{self.dir}/repo"
        self.cache = f"{self.dir}/cache"
        os.makedirs(f"{self.root}/scripts")
        os.makedirs(f"{self.root}/mods")
        os.makedirs(f"{self.cache}/emulators/buildbot")
        shutil.copy(f"{util.ROOT}/scripts/shipped_cores.sh", f"{self.root}/scripts/")
        self.core = "mgba_libretro_android.so"
        self.zip = f"{self.dir}/{self.core}.zip"
        with zipfile.ZipFile(self.zip, "w") as z:
            z.writestr(self.core, "the nightly's core")
        self.lock("%s.zip  %s  https://x/%s.zip" % (self.core, sha(self.zip), self.core))
        self.archive({f"{RA}/cores/{self.core}": b"the nightly's core", f"{RA}/info/mgba.info": b"info",
                      f"{RA}/retroarch.cfg": b"not taken"})

    def lock(self, core_row):
        with open(f"{self.root}/mods/retroarch-cores.lock", "w") as f:
            f.write("# nightlies\n%s\nfake08_libretro_android.so.zip  bundled\n"
                    "info.zip  %s  https://x/info.zip\nPPSSPP.zip  %s  https://x/PPSSPP.zip\n"
                    % (core_row, "a" * 64, "b" * 64))

    def archive(self, files):
        tar = f"{self.dir}/ra.tar"
        with tarfile.open(tar, "w") as t:
            for name, data in files.items():
                p = f"{self.dir}/member"
                with open(p, "wb") as f:
                    f.write(data)
                t.add(p, name)
        subprocess.run(["zstd", "-q", "-f", tar, "-o", f"{self.dir}/retroarch.tar.zst"], check=True)

    def take(self, *args):
        return subprocess.run(["bash", f"{self.root}/scripts/shipped_cores.sh", *args,
                               f"{self.dir}/retroarch.tar.zst", self.cache], capture_output=True, text=True)

    def copy(self, name):
        out = f"{self.dir}/out"
        if os.path.exists(out):
            os.remove(out)
        env = dict(os.environ, LOCK=f"{self.root}/mods/retroarch-cores.lock",
                   SHIPPED=f"{self.root}/mods/retroarch-cores-shipped.lock", CACHE=f"{self.cache}/emulators")
        r = subprocess.run(["bash", "-euo", "pipefail", "-c", f'source "{util.SCRIPTS}/modlib.sh"\n' + mod_function() +
                            f'if shipped_copy {name} "{out}"; then echo used; else echo no; fi'],
                           env=env, capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        if r.stdout.split() != ["used"]:
            return None
        with open(out, "rb") as f:
            return f.read()

    def test_the_image_copy_stands_in_for_a_missing_nightly(self):
        r = self.take("--write")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.copy(self.core + ".zip"), b"the nightly's core")
        self.assertIsNotNone(self.copy("info.zip"))
        with tarfile.open(f"{self.dir}/out") as t:
            self.assertEqual([m.name for m in t if m.isfile()], ["./mgba.info"])
        self.assertIsNone(self.copy("fake08_libretro_android.so.zip"))

    def test_the_locked_zip_comes_first(self):
        self.take("--write")
        shutil.copy(self.zip, f"{self.cache}/emulators/buildbot/{sha(self.zip)}")
        self.assertIsNone(self.copy(self.core + ".zip"))

    def test_a_damaged_zip_does_not_hide_the_copy(self):
        """The buildbot may no longer have the nightly, so the build would stop with the core in its cache."""
        self.take("--write")
        with open(f"{self.cache}/emulators/buildbot/{sha(self.zip)}", "wb") as f:
            f.write(util.slurp(self.zip)[:-10])
        self.assertEqual(self.copy(self.core + ".zip"), b"the nightly's core")

    def test_a_new_lock_ends_it(self):
        self.take("--write")
        self.lock("%s.zip  %s  https://x/%s.zip" % (self.core, "c" * 64, self.core))
        self.assertIsNone(self.copy(self.core + ".zip"))

    def test_a_damaged_copy_is_not_used(self):
        self.take("--write")
        folder = f"{self.cache}/emulators/shipped"
        for name in os.listdir(folder):
            with open(f"{folder}/{name}", "ab") as f:
                f.write(b"x")
        self.assertIsNone(self.copy(self.core + ".zip"))

    def test_another_builds_archive_is_refused(self):
        self.take("--write")
        shutil.rmtree(f"{self.cache}/emulators/shipped")
        self.archive({f"{RA}/cores/{self.core}": b"another core", f"{RA}/info/mgba.info": b"info"})
        r = self.take()
        self.assertEqual(r.returncode, 1)
        self.assertIn(self.core, r.stderr)
        self.assertIsNone(self.copy(self.core + ".zip"))


class ShippedLock(unittest.TestCase):
    def test_arcade_cores_are_the_tables_own(self):
        """The arcade tables record the unpacked core they were made from: the shipped lock must agree."""
        rows = {r[0]: r[1:] for r in (line.split() for line in util.slurp(
            f"{util.MODS}/retroarch-cores-shipped.lock", text=True).splitlines() if not line.startswith("#"))}
        lock = {r[0]: r[1] for r in (line.split() for line in util.slurp(
            f"{util.MODS}/retroarch-cores.lock", text=True).splitlines() if not line.startswith("#"))}
        checked = 0
        folder = f"{util.MODS}/buttonmap-arcade"
        for name in os.listdir(folder):
            lines = util.slurp(f"{folder}/{name}").split(b"\n")[:12]
            head = dict(line[1:].decode().split("\t", 1) for line in lines if line.startswith(b"#") and b"\t" in line)
            row = rows.get(head.get("core", "") + "_libretro_android.so.zip")
            if row and row[0] == lock[head["core"] + "_libretro_android.so.zip"]:
                self.assertEqual(row, [head["lockSha256"], head["soSha256"]], name)
                checked += 1
        if any(rows[k][0] == lock.get(k) for k in rows if "mame" in k):
            self.assertGreaterEqual(checked, 3)


if __name__ == "__main__":
    unittest.main()
