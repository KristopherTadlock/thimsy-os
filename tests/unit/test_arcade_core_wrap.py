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

    def test_build_refuses_in_a_container_unless_checked(self):
        """A container sees no soong_ui / ninja of the host's WSL distros: build.sh refuses there unless
        docker-build.sh (or the operator) checked the host; the tarball carries what its build needs."""
        build = util.slurp(os.path.join(WRAP, "build.sh"), text=True)
        guard = util.slurp(os.path.join(WRAP, "aosp_guard.sh"), text=True)
        self.assertIn('. "$HERE/aosp_guard.sh"\nif where="$(aosp_busy)"; then', build)
        self.assertIn('if aosp_blind && [[ "${THIMSY_AOSP_IDLE:-}" != checked ]]; then', build)
        self.assertIn("AOSP_PATTERN='soong_ui|ninja'", guard)
        self.assertIn('[[ -f /.dockerenv || -f /run/.containerenv ]]', guard)
        self.assertIn('cp "$ROOT/mods/buttonmap-arcade/mame.tsv" "$src/mods/buttonmap-arcade/"', build)
        self.assertIn("-fno-gnu-unique", build)


class DockerBuild(util.TestCase):
    """docker-build.sh: the host-side check for an AOSP build before `docker compose run arcadewrap`,
    with fake pgrep, wsl.exe and docker on PATH."""

    def run_script(self, busy_here=False, busy_distro=None):
        fake = self.path("bin")
        os.makedirs(fake, exist_ok=True)
        self.write("bin/pgrep", "#!/bin/sh\nexit %d\n" % (0 if busy_here else 1), mode=0o755)
        # wsl.exe -l --running -q: UTF-16 with CRLF, as Windows writes it. -d NAME --exec pgrep ...: busy or not.
        self.write("bin/wsl.exe", "#!/bin/bash\n"
                   "if [ \"$1\" = -l ]; then printf 'Ubuntu\\r\\nthimsy-aosp\\r\\n' | iconv -f UTF-8 -t UTF-16LE; exit 0; fi\n"
                   "[ \"$1\" = -d ] && [ \"$3\" = --exec ] && [ \"$4 $5 $6\" = \"pgrep -x soong_ui|ninja\" ] || exit 9\n"
                   "[ \"$2\" = \"%s\" ] && exit 0\nexit 1\n" % (busy_distro or ""), mode=0o755)
        self.write("bin/docker", "#!/bin/sh\necho \"docker $*\"\n", mode=0o755)
        env = dict(os.environ, PATH=fake + os.pathsep + "/usr/bin:/bin")
        return subprocess.run(["bash", os.path.join(WRAP, "docker-build.sh")], capture_output=True, text=True, env=env)

    def test_idle_runs_the_container_with_the_check_said(self):
        proc = self.run_script()
        self.assertOk(proc)
        self.assertIn("docker compose run --rm -e THIMSY_AOSP_IDLE=checked arcadewrap", proc.stdout)

    def test_a_build_in_any_distro_refuses(self):
        proc = self.run_script(busy_distro="thimsy-aosp")
        self.assertEqual(2, proc.returncode)
        self.assertIn("WSL distro thimsy-aosp", proc.stderr)
        self.assertNotIn("docker", proc.stdout)
        proc = self.run_script(busy_here=True)
        self.assertEqual(2, proc.returncode)
        self.assertIn("this host", proc.stderr)


@util.slow
class HostBuild(util.TestCase):
    def build_test(self, script):
        for tool in ("g++", "gcc", "git", "bash"):
            if not shutil.which(tool):
                self.skipTest("no %s" % tool)
        proc = subprocess.run(["bash", script, "test"], capture_output=True, text=True)
        if proc.returncode == 2 and "AOSP build" in proc.stderr:
            self.skipTest(proc.stderr.strip())
        self.assertOk(proc)
        self.assertRegex(proc.stdout, r"\d+ checks, 0 failed")

    def test_wrap_test_against_a_fake_core(self):
        """tools/arcade-core-wrap/build.sh test: the wrapper and a fake libretro MAME on the host."""
        self.build_test(os.path.join(WRAP, "build.sh"))

    def test_the_source_tarballs_layout_builds_itself(self):
        """The source tarball (build.sh android) has no patch: its build.sh takes the Nano files and
        mame.tsv it carries."""
        nano = "frameworks/base/cmds/gammaos-nano"
        src = self.path("src")
        shutil.copytree(WRAP, os.path.join(src, "tools", "arcade-core-wrap"),
                        ignore=shutil.ignore_patterns("__pycache__"))
        os.makedirs(os.path.join(src, "mods", "buttonmap-arcade"))
        shutil.copy(os.path.join(util.MODS, "buttonmap-arcade", "mame.tsv"), os.path.join(src, "mods", "buttonmap-arcade"))
        patch = os.path.join(util.ROOT, "patches", "thimsy", "0001-thimsy.patch")
        self.assertOk(subprocess.run(["git", "apply", "--include=%s/NanoButtonMapArcade.cpp" % nano,
                                      "--include=%s/NanoButtonMapArcade.h" % nano, patch],
                                     cwd=src, capture_output=True, text=True))
        self.build_test(os.path.join(src, "tools", "arcade-core-wrap", "build.sh"))
