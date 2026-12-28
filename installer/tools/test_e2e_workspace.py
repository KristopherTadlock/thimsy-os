#!/usr/bin/env python3
"""The installer's test scripts (installer/tests/) delete no jobs folder they did not make: a
WORKSPACE may be the one real installs were made in, and its jobs/ hold those devices' backups.
Run with stand-ins for the engine, cargo and gh; standard library only:
python3 -I installer/tools/test_e2e_workspace.py (installer/tests/run-all.sh runs it)."""
import os
import shutil
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TESTS = os.path.join(os.path.dirname(HERE), "tests")
JOB = os.path.join("jobs", "anbernic-rg-cube-heavy", "backup", "run-20261201-101010")


@unittest.skipIf(os.name == "nt", "the scripts run on Linux and macOS")
class Workspace(unittest.TestCase):
    def setUp(self):
        self.tmp = os.path.realpath(tempfile.mkdtemp(prefix="thimsy e2e "))   # a space, as in a real path
        self.addCleanup(shutil.rmtree, self.tmp)
        self.ws = os.path.join(self.tmp, "ws")
        self.pack = os.path.join(self.tmp, "pack")
        self.bin = os.path.join(self.tmp, "bin")
        for d in (self.ws, self.pack, self.bin):
            os.mkdir(d)
        self.calls = os.path.join(self.tmp, "calls")

    def backup_in(self, workspace):
        run = os.path.join(workspace, JOB)
        os.makedirs(run)
        path = os.path.join(run, "prodnv.img")
        with open(path, "w", encoding="utf-8") as f:
            f.write("this device's own")
        return path

    def stub(self, name, code):
        """A program that notes its arguments, one a line, and exits with CODE."""
        path = os.path.join(self.bin, name)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(f'#!/bin/sh\nprintf "%s\\n" "$@" >> "$CALLS"\nexit {code}\n')
        os.chmod(path, 0o755)
        return path

    def run_script(self, script, *args, **env):
        return subprocess.run(["bash", script, *args], capture_output=True, text=True, timeout=60,
                              env={**os.environ, "PATH": self.bin + os.pathsep + os.environ["PATH"],
                                   "CALLS": self.calls, **env})

    def called_with(self):
        if not os.path.exists(self.calls):
            return []
        with open(self.calls, encoding="utf-8") as f:
            return f.read().splitlines()

    def test_a_run_works_in_a_new_folder_each_time(self):
        kept = self.backup_in(self.ws)
        engine = self.stub("engine", 1)
        for _ in range(2):   # the second run after a failed one
            run = self.run_script(os.path.join(TESTS, "e2e.sh"), self.ws, self.pack, ENGINE=engine)
            self.assertNotEqual(run.returncode, 0)
            self.assertIn("This run is left in " + self.ws, run.stderr)
        calls = self.called_with()
        used = [calls[i + 1] for i, arg in enumerate(calls) if arg == "--workspace"]
        self.assertEqual(len(used), 2, calls)
        self.assertEqual(len(set(used)), 2, "the second run got the first one's folder")
        for folder in used:
            self.assertEqual(os.path.dirname(folder), self.ws)
            self.assertFalse(os.path.exists(os.path.join(folder, "jobs")))
        self.assertTrue(os.path.isfile(kept))

    def test_a_passed_run_removes_its_own_folder_only(self):
        # The script's start and end, without the checks between them (they need the real firmware).
        kept = self.backup_in(self.ws)
        with open(os.path.join(TESTS, "e2e.sh"), encoding="utf-8") as f:
            text = f.read()
        start, rest = text.split("# 1. Space check", 1)
        end = rest[rest.index('rm -rf -- "$WS"'):]
        script = os.path.join(self.tmp, "short.sh")
        with open(script, "w", encoding="utf-8", newline="\n") as f:
            f.write(start + 'mkdir -p "$JOB/backup"\n' + end)
        run = self.run_script(script, self.ws, self.pack, ENGINE=self.stub("engine", 0))
        self.assertEqual((run.returncode, run.stdout, run.stderr), (0, "ALL PASS\n", ""))
        self.assertEqual(os.listdir(self.ws), ["jobs"])
        self.assertTrue(os.path.isfile(kept))

    def test_run_all_leaves_the_jobs_alone(self):
        kept = self.backup_in(self.ws)
        self.stub("cargo", 0)
        run = self.run_script(os.path.join(TESTS, "run-all.sh"), self.ws, self.pack, ENGINE=self.stub("engine", 1))
        self.assertIn("== e2e FAILED", run.stderr)   # it got that far
        self.assertTrue(os.path.isfile(kept))

    def test_verify_drafts_refuses_jobs_it_did_not_make(self):
        kept = self.backup_in(os.path.join(self.tmp, "ws"))
        self.stub("gh", 1)
        run = self.run_script(os.path.join(TESTS, "verify-drafts.sh"), self.tmp, "source.pac", "v1")
        self.assertEqual(run.returncode, 2, run.stderr)
        self.assertEqual(self.called_with(), [])
        self.assertTrue(os.path.isfile(kept))


if __name__ == "__main__":
    unittest.main()
