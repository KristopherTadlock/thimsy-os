"""Tests of linux/tools/build_guard.sh and linux/build.sh (IMPLEMENTATION.md E.8, D.4).

The guard runs against a fake /proc/meminfo and /proc/loadavg, fake wsl.exe and
docker first on PATH, and a lock held by this process. It needs flock(1), so it
runs in WSL and is skipped where flock is missing (Git Bash). Nothing here
touches the real lock, the real distros or Docker.

build.sh is run only with --help, --dry-run and refusals, never a build.
"""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

try:
    import fcntl
except ImportError:  # Windows
    fcntl = None

LINUX = Path(__file__).resolve().parent.parent
GUARD = LINUX / "tools" / "build_guard.sh"
BUILD = LINUX / "build.sh"
SH = shutil.which("sh")
FORCE = "--force=I-checked-no-android-build-runs"

WSL_HEADER = "Windows Subsystem for Linux Distributions:"


def meminfo(avail_kb):
    return ("MemTotal:       13000000 kB\nMemFree:          500000 kB\n"
            "MemAvailable:   %8d kB\nBuffers:          100000 kB\n" % avail_kb)


@unittest.skipIf(SH is None or shutil.which("flock") is None or fcntl is None,
                 "needs sh, flock(1) and fcntl (run in WSL)")
class Guard(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-guard-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        self.bin = self.dir / "bin"
        self.bin.mkdir()
        self.lock = self.dir / "thimsy-build.lock"
        self.set_mem(12000000)
        self.set_load("1.50 1.20 1.00 2/300 1234")
        self.set_wsl(["Ubuntu (Default)", "docker-desktop"])
        self.set_docker(["buildroot-cache", "registry"])
        # Called in any other way they fail, as the real docker does over a mistyped --format, which
        # the guard only notes: it would then never see a build's container.
        self.fake("wsl.exe", '[ "$*" = "-l --running" ] || exit 64\ncat "%s"\nexit "$(cat "%s")"\n'
                  % (self.dir / "wsl.out", self.dir / "wsl.rc"))
        self.fake("docker", '[ "$*" = "ps --format {{.Names}}" ] || exit 64\ncat "%s"\nexit "$(cat "%s")"\n'
                  % (self.dir / "docker.out", self.dir / "docker.rc"))
        self.write("wsl.rc", "0")
        self.write("docker.rc", "0")
        self.write("version", "Linux version 6.6.87.2-microsoft-standard-WSL2 (root@host) #1 SMP\n")

    # -- fixtures ------------------------------------------------------------

    def write(self, name, data):
        mode = "wb" if isinstance(data, bytes) else "w"
        with open(self.dir / name, mode) as f:
            f.write(data)

    def fake(self, name, body):
        p = self.bin / name
        p.write_text("#!/bin/sh\n" + body)
        p.chmod(0o755)

    def set_mem(self, kb):
        self.write("meminfo", meminfo(kb))

    def set_load(self, text):
        self.write("loadavg", text + "\n")

    def set_wsl(self, names, utf16=True):
        text = "\r\n".join([WSL_HEADER] + names) + "\r\n"
        self.write("wsl.out", text.encode("utf-16-le") if utf16 else text.encode("utf-8"))

    def set_docker(self, names):
        self.write("docker.out", "".join(n + "\n" for n in names))

    def env(self, **extra):
        env = {
            "PATH": "%s:%s" % (self.bin, os.environ.get("PATH", "/usr/bin:/bin")),
            "HOME": str(self.dir),
            "TMPDIR": str(self.dir),
            "THIMSY_GUARD_LOCK": str(self.lock),
            "THIMSY_GUARD_MEMINFO": str(self.dir / "meminfo"),
            "THIMSY_GUARD_LOADAVG": str(self.dir / "loadavg"),
            "THIMSY_GUARD_PROC_VERSION": str(self.dir / "version"),
        }
        env.update(extra)
        return env

    def guard(self, *args, **env):
        p = subprocess.run([SH, str(GUARD)] + list(args), env=self.env(**env),
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           universal_newlines=True, timeout=30)
        return p.returncode, p.stdout, p.stderr

    def hold_lock(self):
        f = open(self.lock, "a")
        fcntl.flock(f.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        self.addCleanup(f.close)
        return f

    def assertRefused(self, result, text):
        code, _, err = result
        self.assertEqual(code, 3, err)
        self.assertIn(text, err)

    def assertPassed(self, result):
        code, _, err = result
        self.assertEqual(code, 0, err)

    # -- full mode (linux/build.sh) ------------------------------------------

    def test_passes_when_clear(self):
        self.assertPassed(self.guard())
        self.assertEqual(sorted(p.name for p in self.dir.glob("build_guard.*")), [])

    def test_memory_under_the_floor(self):
        self.set_mem(8999999)
        self.assertRefused(self.guard(), "MemAvailable is 8999999 kB, under the floor of 9000000 kB")
        self.set_mem(9000000)
        self.assertPassed(self.guard())

    def test_unreadable_meminfo(self):
        self.write("meminfo", "MemTotal: 1 kB\n")
        self.assertRefused(self.guard(), "cannot read MemAvailable")

    def test_lock_held(self):
        self.hold_lock()
        self.assertRefused(self.guard(), "is held by another build")
        self.assertRefused(self.guard("--", "true"), "is held by another build")

    def test_unopenable_lock(self):
        self.assertRefused(self.guard(THIMSY_GUARD_LOCK=str(self.dir / "no" / "such" / "dir" / "x")),
                           "cannot open the build lock")

    def test_aosp_distro_running(self):
        self.set_wsl(["Ubuntu (Default)", "thimsy-aosp", "docker-desktop"])
        self.assertRefused(self.guard(), "WSL distro thimsy-aosp is running")
        self.set_wsl(["thimsy-aosp (Default)", "Ubuntu"], utf16=False)
        self.assertRefused(self.guard(), "WSL distro thimsy-aosp is running")

    def test_similar_distro_name_is_not_the_aosp_one(self):
        self.set_wsl(["Ubuntu (Default)", "thimsy-aosp-old", "my-thimsy-aosp"])
        self.assertPassed(self.guard())

    def test_wsl_failing_or_missing_refuses(self):
        self.write("wsl.rc", "1")
        self.assertRefused(self.guard(), "wsl.exe -l --running failed")
        self.assertRefused(self.guard(THIMSY_GUARD_WSL=str(self.dir / "absent" / "wsl.exe")),
                           "not found (is WSL interop on?)")

    def test_outside_wsl_the_lock_and_distros_are_only_noted(self):
        # A CI runner or a plain Linux host (CU-W40-A3-1): no WSL lock directory, no wsl.exe.
        self.write("version", "Linux version 6.8.0-1017-azure (buildd@lcy02) #20-Ubuntu SMP\n")
        env = dict(THIMSY_GUARD_LOCK=str(self.dir / "no" / "such" / "dir" / "x"),
                   THIMSY_GUARD_WSL=str(self.dir / "absent" / "wsl.exe"))
        code, _, err = self.guard("--light", "--target", "check-unit", **env)
        self.assertEqual(code, 0, err)
        self.assertIn("note: not WSL: no build lock", err)
        self.assertIn("note: not WSL: no WSL distros to check", err)
        # Memory, load and the Android build's containers still refuse.
        self.set_mem(5000000)
        self.assertRefused(self.guard(**env), "under the floor")
        self.set_mem(12000000)
        self.set_load("9.00 1 1 1/1 1")
        self.assertRefused(self.guard(**env), "above 8")
        self.set_load("1.00 1 1 1/1 1")
        self.set_docker(["thimsy-aosp-build-1"])
        self.assertRefused(self.guard(**env), "docker container thimsy-aosp-build-1 is running")

    def test_wsl_or_an_unreadable_proc_version_keeps_every_check(self):
        env = dict(THIMSY_GUARD_WSL=str(self.dir / "absent" / "wsl.exe"))
        self.assertRefused(self.guard(**env), "not found (is WSL interop on?)")
        self.assertRefused(self.guard(THIMSY_GUARD_PROC_VERSION=str(self.dir / "nope"), **env),
                           "not found (is WSL interop on?)")
        # Outside WSL, a lock that does open is still probed.
        self.write("version", "Linux version 6.8.0 (buildd) #1 SMP\n")
        self.hold_lock()
        self.assertRefused(self.guard(), "is held by another build")

    def test_android_build_container(self):
        self.set_docker(["buildroot-cache", "thimsy-aosp-build-1"])
        self.assertRefused(self.guard(), "docker container thimsy-aosp-build-1 is running")

    def test_the_linux_builds_own_container(self):
        # It can outlive build.sh, and the lock goes with the script: its name keeps the next build away.
        text = BUILD.read_text(encoding="utf-8")
        name = text.split('\nCONTAINER="', 1)[1].split('"', 1)[0]
        self.assertIn('docker run --rm --init --name "$CONTAINER"', text)
        self.set_docker([name])
        self.assertRefused(self.guard(FORCE), "docker container %s is running" % name)

    def test_docker_that_does_not_answer_is_only_noted(self):
        self.write("docker.rc", "1")
        code, _, err = self.guard()
        self.assertEqual(code, 0, err)
        self.assertIn("note: docker ps failed", err)

    def test_load_above_eight(self):
        self.set_load("9.50 7.00 6.00 3/400 99")
        self.assertRefused(self.guard(), "the one-minute load is 9.50, above 8")
        self.set_load("8.00 9.00 9.00 3/400 99")
        self.assertPassed(self.guard())

    def test_every_reason_is_listed(self):
        self.set_mem(1000)
        self.set_load("12.0 1 1 1/1 1")
        self.set_wsl(["thimsy-aosp"])
        code, _, err = self.guard()
        self.assertEqual(code, 3)
        for text in ("MemAvailable", "thimsy-aosp", "load"):
            self.assertIn(text, err)

    # -- --force ----------------------------------------------------------------

    def test_force_skips_memory_and_load_only(self):
        self.set_mem(1000)
        self.set_load("15.0 1 1 1/1 1")
        self.assertPassed(self.guard(FORCE))
        self.set_wsl(["thimsy-aosp"])
        self.assertRefused(self.guard(FORCE), "WSL distro thimsy-aosp is running")
        self.set_wsl(["Ubuntu"])
        self.set_docker(["thimsy-build"])
        self.assertRefused(self.guard(FORCE), "docker container thimsy-build is running")
        self.set_docker([])
        self.hold_lock()
        self.assertRefused(self.guard(FORCE), "is held by another build")

    def test_force_needs_its_typed_confirmation(self):
        for arg in ("--force", "--force=yes", "--force=I-checked"):
            with self.subTest(arg=arg):
                self.assertRefused(self.guard(arg), "needs its typed confirmation")

    # -- --light (the C++ test Makefiles) -----------------------------------------

    def test_light_lets_only_small_targets_through_an_android_build(self):
        self.set_wsl(["thimsy-aosp"])
        for t in ("check-compat", "check-unit-0", "libthimsy", "thimsy-session", "thimsy-padd",
                  "libthimsy-audioroute", "thimsy-eq"):
            with self.subTest(target=t):
                code, _, err = self.guard("--light", "--target", t)
                self.assertEqual(code, 0, err)
                self.assertIn("allowed small target %s despite" % t, err)
        for t in ("check-unit", "syntax-core", "headless"):
            with self.subTest(target=t):
                code, _, err = self.guard("--light", "--target=" + t)
                self.assertEqual(code, 3, err)
                self.assertIn("only these targets run", err)
        self.assertRefused(self.guard("--light"), "thimsy-aosp is running")

    def test_light_treats_lock_and_load_as_android_signs(self):
        self.hold_lock()
        self.set_load("11.0 1 1 1/1 1")
        self.assertPassed(self.guard("--light", "--target", "check-unit-0"))
        self.assertRefused(self.guard("--light", "--target", "headless"), "held by another build")

    def test_light_memory_floors(self):
        self.set_mem(7000000)
        self.assertPassed(self.guard("--light", "--target", "check-unit-0"))
        self.assertRefused(self.guard("--light", "--target", "syntax-core"), "under the floor of 9000000 kB")
        self.set_mem(5999999)
        self.assertRefused(self.guard("--light", "--target", "check-unit-0"),
                           "under the floor of 6000000 kB")

    # -- holding the lock around a command ---------------------------------------

    PROBE = 'if flock -n "$1" true; then echo free; else echo held; fi'

    def test_command_runs_holding_the_lock(self):
        code, out, err = self.guard("--", "sh", "-c", self.PROBE, "sh", str(self.lock))
        self.assertEqual(code, 0, err)
        self.assertEqual(out.strip(), "held")
        with open(self.lock, "a") as f:  # released when the command ended
            fcntl.flock(f.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)

    def test_light_command_does_not_take_the_lock(self):
        code, out, err = self.guard("--light", "--target", "libthimsy", "--",
                                    "sh", "-c", self.PROBE, "sh", str(self.lock))
        self.assertEqual(code, 0, err)
        self.assertEqual(out.strip(), "free")

    def test_command_status_passes_through_and_refusal_skips_it(self):
        self.assertEqual(self.guard("--", "sh", "-c", "exit 7")[0], 7)
        self.set_mem(1)
        marker = self.dir / "ran"
        self.assertRefused(self.guard("--", "touch", str(marker)), "MemAvailable")
        self.assertFalse(marker.exists())

    def test_usage(self):
        self.assertEqual(self.guard("--bogus")[0], 2)
        self.assertEqual(self.guard("--")[0], 2)
        code, out, _ = self.guard("--help")
        self.assertEqual(code, 0)
        self.assertIn("--light", out)
        self.assertIn("Exit status", out)  # the last line of the header


def posix(path):
    return str(path).replace("\\", "/")


@unittest.skipIf(SH is None, "needs sh")
class BuildSh(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-build-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        self.work = self.dir / "work"

    def files(self):
        """What lies in the work and build folders."""
        return {p: p.is_file() and p.read_bytes() for d in (self.work, self.dir / "build") if d.exists()
                for p in (d, *d.rglob("*"))}

    def build(self, *args, env=None, script=None):
        base = {k: v for k, v in os.environ.items() if not k.startswith("THIMSY_")}
        base.update({"THIMSY_PYTHON": posix(sys.executable), "THIMSY_WORK": posix(self.work),
                     "THIMSY_BUILD_DIR": posix(self.dir / "build")})
        base.update(env or {})
        env = base
        before = self.files()
        p = subprocess.run([SH, posix(script or BUILD)] + list(args), env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           universal_newlines=True, timeout=120)
        if "--dry-run" in args:
            self.assertEqual(self.files(), before, "a dry run must write and remove nothing")
        return p.returncode, p.stdout, p.stderr

    def test_publish_refused_for_a_target_not_marked_publish(self):
        for target in ("thimsy_v8_0", "thimsy_v8_2", "thimsy_qemu_aarch64_hw"):
            with self.subTest(target=target):
                code, out, err = self.build("--publish", target)
                self.assertEqual(code, 4, err)
                self.assertIn('is not marked "publish": true', err)
                self.assertEqual(out, "")
        self.assertFalse(self.work.exists())

    def test_dry_run_puts_the_guard_before_any_work(self):
        # The last release's images, which a real --publish run removes first (build() compares).
        old = self.work / "images/thimsy_v8_0_release/thimsy-linux-old.img.gz"
        old.parent.mkdir(parents=True)
        old.write_text("old")
        code, out, err = self.build("--dry-run", "--publish", "thimsy_v8_0_release")
        self.assertEqual(code, 0, err)
        steps = [line.split(":", 1)[0] for line in out.splitlines()]
        self.assertIn("guard", steps)
        first_work = min(steps.index(s) for s in ("buildroot", "archive", "docker"))
        self.assertLess(steps.index("guard"), first_work)
        self.assertTrue(all(s == "check" for s in steps[:steps.index("guard")]))
        self.assertIn("make all sdk legal-info", out)
        self.assertIn("(the whole repository, I41)", out)

    def test_dry_run_of_a_hardware_pack(self):
        code, out, err = self.build("--dry-run", "thimsy_qemu_aarch64_hw")
        self.assertEqual(code, 0, err)
        self.assertIn("then make all (log:", out)
        self.assertNotIn("legal-info", out)
        code, out, err = self.build("--dry-run", "thimsy_v8_2", "linux-rebuild", "all")
        self.assertIn("then make linux-rebuild all (log:", out)

    def test_fetch_is_a_download_in_its_own_tree(self):
        # BUILD-4: make source plus the extract steps, in output-<target>-fetch, with the forced
        # hash checks off for that tree only; then pin_hashes.py --check; no creds, stamp or images.
        for target, kind in (("thimsy_v8_0", "tier"), ("thimsy_qemu_aarch64_hw", "hw")):
            with self.subTest(target=target):
                code, out, err = self.build("--dry-run", "--fetch", target)
                self.assertEqual(code, 0, err)
                steps = [line.split(":", 1)[0] for line in out.splitlines()]
                self.assertLess(steps.index("guard"), steps.index("docker"))
                self.assertNotIn("creds", steps)
                self.assertEqual(steps[-1], "pin")
                self.assertIn("make O=/build/output-%s-fetch %s_defconfig with BR2_DOWNLOAD_FORCE_CHECK_HASHES "
                              "off in this tree only" % (target, target), out)
                self.assertIn("then make source and <package>-extract", out)
                self.assertIn("log: images/%s/fetch.log" % target, out)
                self.assertIn("tools/pin_hashes.py --check --dl dl --build $THIMSY_BUILD_DIR/output-%s-fetch/build"
                              % target, out)
                self.assertNotIn("then make all", out)
        # A real build's tree and log stay as they were.
        code, out, err = self.build("--dry-run", "thimsy_v8_0")
        self.assertIn("make O=/build/output-thimsy_v8_0 thimsy_v8_0_defconfig, tools/defconfig.py "
                      "--verify-config, then make all sdk (log: images/thimsy_v8_0/build.log;", out)
        self.assertIn("creds", [line.split(":", 1)[0] for line in out.splitlines()])

    def test_fetch_argument_errors(self):
        for args, text in ((("--fetch", "thimsy_v8_0", "all"), "--fetch takes no make targets"),
                           (("--fetch", "--publish", "thimsy_v8_0_release"), "a public build is a real build"),
                           (("--fetch", "card", "qemu-virt"), "card re-runs")):
            with self.subTest(args=args):
                code, out, err = self.build("--dry-run", *args)
                self.assertEqual(code, 2, err)
                self.assertIn(text, err)
                self.assertEqual(out, "")

    def test_fetch_keeps_real_builds_fail_closed(self):
        # The container turns the forced checks off only in a fetch run's defconfig, refuses a
        # real build whose .config lacks them, and hands the waiting downloads to external.mk,
        # which refuses them in a build that checks every hash.
        text = BUILD.read_text(encoding="utf-8")
        self.assertIn('O="/build/$OUT_NAME"', text)
        self.assertIn('OUT_NAME="output-$TARGET-fetch"', text)
        fetch_part = text[text.index('if [ "$FETCH" = 1 ]; then\n    # This run only'):]
        self.assertIn('echo "# BR2_DOWNLOAD_FORCE_CHECK_HASHES is not set" >>/tmp/defconfig', fetch_part)
        self.assertIn("pin_hashes.py --placeholders --config", text)
        self.assertIn('THIMSY_FETCH_NO_CHECK_HASH_FOR="$nocheck" source $extract', text)
        self.assertIn('[ -f "$sdk" ]', text)
        self.assertIn('[ -z "${THIMSY_DEVICES:-}" ] && [ "$FETCH" = 0 ]; then', text)
        ext = (LINUX / "external.mk").read_text(encoding="utf-8")
        self.assertIn("BR_NO_CHECK_HASH_FOR += $(THIMSY_FETCH_NO_CHECK_HASH_FOR)", ext)
        self.assertRegex(ext, r"ifeq \(\$\(BR2_DOWNLOAD_FORCE_CHECK_HASHES\),y\)\n\$\(error ")
        # The container's script is one single-quoted sh -c argument: no quote may end it early.
        body = text[text.index('"$DOCKER_IMAGE" sh -euc \'') + len('"$DOCKER_IMAGE" sh -euc \''):]
        body = body[:body.index("\n' || die 1")]
        self.assertNotIn("'", body)

    def test_dry_run_passes_force_to_the_guard(self):
        code, out, err = self.build("--dry-run", FORCE, "thimsy_v8_2")
        self.assertEqual(code, 0, err)
        self.assertIn("build_guard.sh %s --" % FORCE, out)

    def test_usage_errors(self):
        self.assertEqual(self.build()[0], 2)
        self.assertEqual(self.build("--bogus", "thimsy_v8_0")[0], 2)
        code, _, err = self.build("--dry-run", "no_such_target")
        self.assertEqual(code, 2)
        self.assertIn("known: thimsy_v8_0", err)
        code, _, err = self.build("card")
        self.assertEqual(code, 2)
        self.assertIn("no device given", err)

    def test_card_runs_the_hardware_packs_post_image_for_its_devices(self):
        code, out, err = self.build("--dry-run", "card", "qemu-virt")
        self.assertEqual(code, 0, err)
        self.assertIn("make O=/build/output-thimsy_qemu_aarch64_hw thimsy_qemu_aarch64_hw_defconfig", out)
        self.assertIn("then make target-post-image (log: images/thimsy_qemu_aarch64_hw/build.log; "
                      'environment THIMSY_BUILD_TARGET=thimsy_qemu_aarch64_hw THIMSY_DEVICES="qemu-virt")', out)
        steps = [line.split(":", 1)[0] for line in out.splitlines()]
        self.assertLess(steps.index("guard"), steps.index("card"))
        self.assertNotIn("archive", steps)  # nothing is rebuilt, so no sources
        self.assertNotIn("buildroot", steps)
        code, out, err = self.build("--dry-run", "card", "anbernic-rg-arc-s", "anbernic-rg-arc-d",
                                    "anbernic-rg-arc-s")
        self.assertEqual(code, 0, err)
        self.assertIn('then make target-post-image (log: images/thimsy_rk3566_hw/build.log; environment '
                      'THIMSY_BUILD_TARGET=thimsy_rk3566_hw THIMSY_DEVICES="anbernic-rg-arc-s anbernic-rg-arc-d")', out)
        # CU-FIRST-BOOT-15: --dev is the same family's pack on the development tier.
        code, out, err = self.build("--dry-run", "card", "--dev", "anbernic-rg-arc-d")
        self.assertEqual(code, 0, err)
        self.assertIn('environment THIMSY_BUILD_TARGET=thimsy_rk3566_hw_dev THIMSY_DEVICES="anbernic-rg-arc-d")', out)

    def test_card_argument_errors(self):
        for args, text in ((("card", "no-such-device"), "no board/*/devices/no-such-device.json"),
                           (("card", "../x"), "bad device id"),
                           (("card", "Qemu-Virt"), "bad device id"),
                           (("card", "--dev"), "no device given"),
                           (("card", "--dev", "qemu-virt"), "no *_dev hardware target"),
                           (("card", "qemu-virt", "anbernic-rg-arc-d"), "one family per run"),
                           (("--publish", "card", "qemu-virt"), "--publish"),
                           (("--clean", "card", "qemu-virt"), "--clean")):
            with self.subTest(args=args):
                code, out, err = self.build("--dry-run", *args)
                self.assertEqual(code, 2, err)
                self.assertIn(text, err)
                self.assertEqual(out, "")

    def test_targets_export_the_build_target(self):
        code, out, err = self.build("--dry-run", "thimsy_v8_2")
        self.assertEqual(code, 0, err)
        self.assertIn("then make all sdk (log: images/thimsy_v8_2/build.log; environment "
                      "THIMSY_BUILD_TARGET=thimsy_v8_2)", out)
        self.assertNotIn("THIMSY_DEVICES", out)
        text = BUILD.read_text(encoding="utf-8")
        self.assertIn('-e THIMSY_BUILD_TARGET="$TARGET"', text)
        self.assertIn("export THIMSY_BUILD_TARGET", text)

    # -- release builds: the version System Information shows (W40-D15g)

    def version_line(self, out):
        lines = [l for l in out.splitlines() if l.startswith("version: ")]
        self.assertEqual(len(lines), 1, out)
        return lines[0]

    def test_version_step_names_the_release_and_the_commit(self):
        code, out, err = self.build("--dry-run", "thimsy_v8_0", env={
            "THIMSY_RELEASE": "test 48", "THIMSY_COMMIT": "4bf96ed", "THIMSY_OS_VERSION": "0.1.0"})
        self.assertEqual(code, 0, err)
        self.assertIn('System Information shows "Thimsy 0.1.0 test 48" and "Commit 4bf96ed" '
                      "(ro.thimsy.version=0.1.0, ro.thimsy.release=test 48, ro.thimsy.commit=4bf96ed)",
                      self.version_line(out))
        steps = [line.split(":", 1)[0] for line in out.splitlines()]
        self.assertEqual(steps.index("version"), steps.index("guard") + 1)
        code, out, err = self.build("--dry-run", "thimsy_v8_0", env={
            "THIMSY_COMMIT": "4bf96ed-dirty", "THIMSY_OS_VERSION": "0.1.0"})
        self.assertIn('shows "Thimsy 0.1.0" and "Commit 4bf96ed-dirty"', self.version_line(out))

    def test_the_panel_console_switch_reaches_the_container(self):
        # docker gets a fixed list of variables; 25-boot-img.sh runs inside it.
        text = BUILD.read_text(encoding="utf-8")
        docker = text[text.index("docker run --rm"):text.index('"$DOCKER_IMAGE" sh -euc')]
        self.assertIn('-e THIMSY_PANEL_CONSOLE="${THIMSY_PANEL_CONSOLE:-0}"', docker)
        for env, said in (({"THIMSY_PANEL_CONSOLE": "1"}, True), ({"THIMSY_PANEL_CONSOLE": "0"}, False),
                          ({"THIMSY_PANEL_CONSOLE": ""}, False)):
            with self.subTest(env=env):
                code, out, err = self.build("--dry-run", "thimsy_rk3566_hw_dev", env=env)
                self.assertEqual(code, 0, err)
                self.assertIn("environment THIMSY_BUILD_TARGET=thimsy_rk3566_hw_dev" +
                              (" THIMSY_PANEL_CONSOLE=1)" if said else ")"), out)

    def test_release_and_commit_are_checked(self):
        for env, text in (({"THIMSY_RELEASE": "test  48"}, "THIMSY_RELEASE must be"),
                          ({"THIMSY_RELEASE": "x" * 41}, "longer than 40"),
                          ({"THIMSY_COMMIT": "123"}, "7 to 40 hex digits"),
                          ({"THIMSY_COMMIT": "zzzzzzz"}, "git commit hash")):
            with self.subTest(env=env):
                code, out, err = self.build("--dry-run", "thimsy_v8_0", env=env)
                self.assertEqual(code, 2, err)
                self.assertIn(text, err)

    def clone(self):
        """A clone of this repository with this build.sh committed, so its tags are ours to add."""
        git = shutil.which("git")
        if git is None:
            self.skipTest("needs git")
        src = LINUX.parent
        if subprocess.run([git, "-C", str(src), "rev-parse", "HEAD"], stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL).returncode:
            self.skipTest("needs a git checkout")
        repo = self.dir / "repo"
        subprocess.run([git, "clone", "-q", "--shared", str(src), str(repo)], check=True,
                       timeout=300)
        shutil.copyfile(str(BUILD), str(repo / "linux" / "build.sh"))
        g = [git, "-C", str(repo), "-c", "user.name=t", "-c", "user.email=t@example.invalid"]
        subprocess.run(g + ["commit", "-q", "--allow-empty", "-am", "build.sh under test"], check=True)
        return g, repo / "linux" / "build.sh"

    def test_publish_takes_the_version_from_heads_tag(self):
        g, script = self.clone()
        env = {"THIMSY_RELEASE": "test 48"}
        code, out, err = self.build("--dry-run", "--publish", "thimsy_v8_0_release", env=env,
                                    script=script)
        self.assertEqual(code, 0, err)
        self.assertIn("check: would refuse: --publish needs HEAD to carry a release tag", out)
        subprocess.run(g + ["tag", "not-a-release"], check=True)
        code, out, err = self.build("--dry-run", "--publish", "thimsy_v8_0_release", env=env,
                                    script=script)
        self.assertIn("needs HEAD to carry a release tag", out)
        subprocess.run(g + ["tag", "v0.1.0"], check=True)
        code, out, err = self.build("--dry-run", "--publish", "thimsy_v8_0_release", env=env,
                                    script=script)
        self.assertEqual(code, 0, err)
        self.assertNotIn("would refuse", out)
        line = self.version_line(out)
        self.assertIn('System Information shows "Thimsy 0.1.0 test 48" and "Commit ', line)
        self.assertNotIn("-dirty", line)
        self.assertIn("thimsy-os-v0.1.0-source.tar.gz", out)
        code, out, err = self.build("--dry-run", "--publish", "thimsy_v8_0_release",
                                    env={"THIMSY_OS_VERSION": "9.9"}, script=script)
        self.assertIn("THIMSY_OS_VERSION=9.9 differs from HEAD's tag v0.1.0", out)
        # A build after the tag: the newest v tag it reaches.
        subprocess.run(g + ["commit", "-q", "--allow-empty", "-m", "later"], check=True)
        code, out, err = self.build("--dry-run", "thimsy_v8_0", script=script)
        self.assertEqual(code, 0, err)
        self.assertIn('shows "Thimsy 0.1.0" and "Commit ', self.version_line(out))

    def test_export_assets_is_called_as_the_tool_takes_it(self):
        """nano_tree.py export-assets OUT: build.sh's call must parse with the tool's own parser."""
        import re
        text = BUILD.read_text(encoding="utf-8")
        calls = re.findall(r'nano_tree\.py" export-assets (.*)', text)
        self.assertEqual(len(calls), 1, calls)
        args = calls[0].split()
        self.assertFalse([a for a in args if a.startswith("-")], args)
        sys.path.insert(0, str(LINUX.parent / "tools" / "nano-tree"))
        try:
            import nano_tree
        finally:
            sys.path.pop(0)
        seen = {}
        with unittest.mock.patch.object(nano_tree, "cmd_export_assets",
                                        lambda a: seen.setdefault("out", a.out) and 0):
            nano_tree.main(["export-assets"] + [a.strip('"') for a in args])
        self.assertEqual(seen["out"], args[0].strip('"'))

    def stamp(self, target, sha):
        d = self.dir / "build" / ("output-" + target) / "images"
        d.mkdir(parents=True, exist_ok=True)
        (d / "thimsy-build.stamp").write_text("sha=%s\nversion=v\ntarget=%s\npublish=0\ndirty=0\n" % (sha, target))

    def test_cards_need_a_finished_tier(self):
        # A failed tier build leaves the older root in its images folder and no stamp.
        refused = "check: would refuse: thimsy_v8_0 has no finished build"
        for args in (("thimsy_qemu_aarch64_hw",), ("card", "qemu-virt")):
            with self.subTest(args=args):
                self.assertIn(refused, self.build("--dry-run", *args)[1])
        # One package of the pack makes no card; a fetch run only downloads.
        self.assertNotIn(refused, self.build("--dry-run", "thimsy_qemu_aarch64_hw", "linux-rebuild")[1])
        self.assertNotIn(refused, self.build("--dry-run", "--fetch", "thimsy_qemu_aarch64_hw")[1])
        self.stamp("thimsy_v8_0", "a" * 40)
        self.assertNotIn(refused, self.build("--dry-run", "thimsy_qemu_aarch64_hw")[1])

    def test_card_needs_a_pack_finished_at_this_commit(self):
        self.stamp("thimsy_v8_0", "a" * 40)
        out = self.build("--dry-run", "card", "qemu-virt")[1]
        self.assertIn("last finished build is from no commit", out)
        head = out.split("HEAD is ", 1)[1].split(":", 1)[0]
        self.stamp("thimsy_qemu_aarch64_hw", "b" * 40)
        self.assertIn("last finished build is from " + "b" * 40, self.build("--dry-run", "card", "qemu-virt")[1])
        self.stamp("thimsy_qemu_aarch64_hw", head)
        self.assertNotIn("last finished build", self.build("--dry-run", "card", "qemu-virt")[1])

    def test_a_tree_of_unknown_origin_needs_clean(self):
        # Built before build.sh recorded what its packages are made from: going on would call it up to date.
        refused = "check: would refuse: output-thimsy_v8_0 has no record of what its packages were built from"
        out = self.dir / "build/output-thimsy_v8_0"
        out.mkdir(parents=True)
        (out / ".config").write_text("")     # a run that stopped before it built anything
        self.assertNotIn(refused, self.build("--dry-run", "thimsy_v8_0")[1])
        (out / "per-package").mkdir()
        self.assertIn(refused, self.build("--dry-run", "thimsy_v8_0")[1])
        for args in (("--clean", "thimsy_v8_0"), ("--fetch", "thimsy_v8_0")):
            with self.subTest(args=args):
                self.assertNotIn(refused, self.build("--dry-run", *args)[1])
        # Buildroot's version moved: what it changed in its own packages is followed by nothing.
        (out / "thimsy-tree.json").write_text('{\n "buildroot": "2026.08.1",\n "packages": {}\n}\n')
        other = "check: would refuse: output-thimsy_v8_0 was built with another Buildroot"
        now = self.build("--dry-run", "thimsy_v8_0")[1]
        self.assertNotIn(refused, now)
        self.assertIn(other, now)
        self.assertNotIn(other, self.build("--dry-run", "--clean", "thimsy_v8_0")[1])
        version = re.search(r'(?m)^BR_VERSION="(.*)"$', BUILD.read_text(encoding="utf-8")).group(1)
        archives = self.dir / "archives"
        archives.write_text("")
        subprocess.run([sys.executable, str(LINUX / "tools/tree_changes.py"), "--linux", str(self.dir), "--archives",
                        str(archives), "--buildroot", version, "--out", str(out / "thimsy-tree.json")], check=True)
        now = self.build("--dry-run", "thimsy_v8_0")[1]
        self.assertNotIn(refused, now)
        self.assertNotIn(other, now)

    def test_words_that_only_set_variables_keep_the_default_targets(self):
        self.assertIn("then make BR2_JLEVEL=4 all sdk (log:", self.build("--dry-run", "thimsy_v8_0", "BR2_JLEVEL=4")[1])
        self.assertIn("then make BR2_JLEVEL=4 linux-rebuild (log:",
                      self.build("--dry-run", "thimsy_v8_0", "BR2_JLEVEL=4", "linux-rebuild")[1])

    def test_help(self):
        code, out, _ = self.build("--help")
        self.assertEqual(code, 0)
        self.assertIn("--publish", out)
        self.assertIn("Exit status", out)


if __name__ == "__main__":
    unittest.main()
