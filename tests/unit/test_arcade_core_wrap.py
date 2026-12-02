"""Thimsy's names wrapper for libretro MAME (tools/arcade-core-wrap, arcade_controls_plan.md §15): how
mods/10-update-emulators.sh installs it, and (slow) its host test against a fake core."""
import hashlib
import os
import re
import shutil
import subprocess

from tests import util

WRAP = os.path.join(util.ROOT, "tools", "arcade-core-wrap")
BUILD = os.path.join(util.MODS, "10-update-emulators.sh")
START = "# Thimsy's names wrapper for libretro MAME"
END = "\nfetch_locked info.zip"


def install_block():
    text = util.slurp(BUILD, text=True)
    return text[text.index(START):text.index(END)]


class Install(util.TestCase):
    def setUp(self):
        super().setUp()
        self.cores = self.path("tree/data/data/com.retroarch.aarch64/cores")
        self.core = b"\x7fELF the buildbot's mamearcade"
        self.wrapper = b"\x7fELF Thimsy's wrapper"
        self.write("tree/data/data/com.retroarch.aarch64/cores/mamearcade_libretro_android.so", self.core)
        self.write("tree/sdcard/Android/data/com.retroarch.aarch64/files/retroarch.cfg", 'video_driver = "gl"\n')

    def run_block(self, sha, cache=True, env=None):
        """The script's wrapper step, as the mod runs it: pinned to sha, with the wrapper in its cache."""
        if cache:
            self.write("cache/arcade-wrap/%s.so" % hashlib.sha256(self.wrapper).hexdigest(), self.wrapper)
        block = install_block().replace('ARCADE_WRAP_SHA256=""', 'ARCADE_WRAP_SHA256="%s"' % sha)
        # No download in a test: curl fails.
        script = ('set -euo pipefail\ncurl() { return 22; }\nwork=%s\nCACHE=%s\ncores_dir=%s\n%s'
                  % (self.path(""), self.path("cache"), self.cores, block))
        return subprocess.run(["bash", "-c", script], capture_output=True, text=True,
                              env=dict(os.environ, **(env or {})))

    def test_pinned_wrapper_takes_the_cores_name(self):
        sha = hashlib.sha256(self.wrapper).hexdigest()
        proc = self.assertOk(self.run_block(sha))
        self.assertIn("added the MAME names wrapper", proc.stdout)
        self.assertEqual(self.wrapper, util.slurp(os.path.join(self.cores, "mamearcade_libretro_android.so")))
        real = os.path.join(self.cores, "thimsy-real", "mamearcade_libretro_android.so")
        self.assertEqual(self.core, util.slurp(real))   # byte for byte the lock's core
        self.assertEqual(0o600, os.stat(real).st_mode & 0o777)
        self.assertEqual(0o700, os.stat(os.path.dirname(real)).st_mode & 0o777)
        # RetroArch's core lock (core_info.c: the core's path with .lck for its extension).
        self.assertTrue(os.path.isfile(os.path.join(self.cores, "mamearcade_libretro_android.lck")))

    def test_not_pinned_or_not_had_ships_the_bare_core(self):
        for sha, cache in (("", True), ("0" * 64, False), ("0" * 64, True)):
            with self.subTest(sha=sha[:4], cache=cache):
                proc = self.assertOk(self.run_block(sha, cache))
                self.assertIn("WARNING:", proc.stderr)
                self.assertEqual(self.core, util.slurp(os.path.join(self.cores, "mamearcade_libretro_android.so")))
                self.assertFalse(os.path.exists(os.path.join(self.cores, "thimsy-real")))
                self.assertFalse(os.path.exists(os.path.join(self.cores, "mamearcade_libretro_android.lck")))
        proc = self.run_block("", env={"REQUIRE_ARCADE_WRAP": "1"})
        self.assertFails(proc, "not pinned yet (REQUIRE_ARCADE_WRAP=1)")

    def test_no_mame_no_wrapper(self):
        os.remove(os.path.join(self.cores, "mamearcade_libretro_android.so"))
        proc = self.assertOk(self.run_block(hashlib.sha256(self.wrapper).hexdigest()))
        self.assertIn("not shipped", proc.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.cores, "mamearcade_libretro_android.so")))

    def test_core_names_must_stay_on(self):
        self.write("tree/sdcard/Android/data/com.retroarch.aarch64/files/retroarch.cfg",
                   'input_descriptor_label_show = "false"\n')
        self.assertFails(self.run_block(""), "input_descriptor_label_show")


class Script(util.TestCase):
    def test_order_and_pin(self):
        text = util.slurp(BUILD, text=True)
        # After the drift guard (which checks the bare core), before the payload is repacked.
        self.assertGreater(text.index(START), text.index("check_arcade_tables.py"))
        self.assertLess(text.index(START), text.index("tar_to_payload"))
        sha = re.search(r'^ARCADE_WRAP_SHA256="([0-9a-f]*)"$', text, re.M)
        self.assertIsNotNone(sha)
        self.assertIn(len(sha.group(1)), (0, 64))
        name = re.search(r"^ARCADE_WRAP_NAME=(\S+)$", text, re.M).group(1)
        build = util.slurp(os.path.join(WRAP, "build.sh"), text=True)
        n = re.search(r"^THIMSY_BUILD=(\d+)$", build, re.M).group(1)
        self.assertEqual("mamearcade-names-thimsy" + n, name)   # the pin names the build it takes
        # The repack takes the new folder and the lock along.
        self.assertIn('"$RA_DATA/cores/thimsy-real" "$RA_DATA/cores/mamearcade_libretro_android.lck"', text)

    def test_wrapper_is_libretros_25_functions(self):
        src = util.slurp(os.path.join(WRAP, "wrap.cpp"), text=True)
        exported = sorted(set(re.findall(r"^EXPORT [^(]*?\b(retro_\w+)\(", src, re.M)))
        self.assertEqual(25, len(exported), exported)
        self.assertIn("retro_set_controller_port_device", exported)
        self.assertIn("#include \"NanoButtonMapArcade.h\"", src)
        self.assertIn("retro_*;", util.slurp(os.path.join(WRAP, "exports.map"), text=True))


@util.slow
class HostBuild(util.TestCase):
    def test_wrap_test_against_a_fake_core(self):
        """tools/arcade-core-wrap/build.sh test: the wrapper and a fake libretro MAME on the host."""
        for tool in ("g++", "gcc", "git", "bash"):
            if not shutil.which(tool):
                self.skipTest("no %s" % tool)
        proc = subprocess.run(["bash", os.path.join(WRAP, "build.sh"), "test"], capture_output=True, text=True)
        if proc.returncode == 2 and "AOSP build" in proc.stderr:
            self.skipTest("an AOSP build is running")
        self.assertOk(proc)
        self.assertRegex(proc.stdout, r"\d+ checks, 0 failed")
