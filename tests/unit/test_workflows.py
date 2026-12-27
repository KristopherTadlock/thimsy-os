"""The GitHub workflows' rules that a new job or step could forget without any run failing: a job
that hangs ends well before GitHub's six hours, and an installer package that was not made is a
red run, not a warning. Reads the YAML as text (no yaml module on every machine).
"""
import glob
import os
import re
import unittest

from tests import util

WORKFLOWS = os.path.join(util.ROOT, ".github", "workflows")


def text_of(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def jobs_of(text):
    """{job: its lines} of a workflow whose jobs are indented by two spaces, as ours are."""
    parts = re.split(r"(?m)^  ([\w-]+):[ \t]*$", text.split("\njobs:\n", 1)[1])
    return dict(zip(parts[1::2], parts[2::2]))


def steps_of(job):
    """The job's steps, each from its "- " to the next one's."""
    return re.split(r"(?m)^      - ", job)[1:]


class Workflows(unittest.TestCase):
    def test_every_job_has_a_time_limit(self):
        paths = sorted(glob.glob(os.path.join(WORKFLOWS, "*.y*ml")))
        self.assertTrue(paths)
        for path in paths:
            jobs = jobs_of(text_of(path))
            self.assertTrue(jobs, path)
            for name, job in jobs.items():
                with self.subTest(workflow=os.path.basename(path), job=name):
                    self.assertRegex(job, r"(?m)^    timeout-minutes: \d+$")

    def test_a_hanging_engine_test_fails_its_job(self):
        """GitHub counts a job that reaches its own time limit as cancelled, which does not hold the
        packages back (below). So each step that runs the engine's tests ends first, by itself, and
        leaves the job time for its other steps."""
        engine = jobs_of(text_of(os.path.join(WORKFLOWS, "installer.yml")))["engine"]
        limit = int(re.search(r"(?m)^    timeout-minutes: (\d+)$", engine).group(1))
        tests = [step for step in steps_of(engine) if re.search(r"cargo test|/test_\w+\.py", step)]
        self.assertTrue(tests)
        total = 0
        for step in tests:
            with self.subTest(step=step.split("\n", 1)[0]):
                own = re.search(r"(?m)^        timeout-minutes: (\d+)$", step)
                self.assertTrue(own)
                total += int(own.group(1))
        self.assertLessEqual(total, limit - 20)   # the other steps' share

    def test_an_installer_upload_without_files_fails(self):
        jobs = jobs_of(text_of(os.path.join(WORKFLOWS, "installer.yml")))
        uploads = [(name, step) for name, job in jobs.items() for step in steps_of(job)
                   if "uses: actions/upload-artifact@" in step]
        self.assertTrue(uploads)
        for name, step in uploads:
            with self.subTest(job=name):
                self.assertRegex(step, r"(?m)^          if-no-files-found: error$")

    def test_a_missing_mac_holds_back_only_the_mac_package(self):
        """GitHub cancels a job that finds no free Mac. The packages need all three systems' tools
        jobs, so without a condition of their own the Windows and Linux ones are skipped too; a job
        that failed must still hold them back."""
        app = jobs_of(text_of(os.path.join(WORKFLOWS, "installer.yml")))["app"]
        condition = re.search(r"(?m)^    if: \$\{\{ (.*) \}\}$", app).group(1)
        self.assertEqual(condition, "!cancelled() && !contains(needs.*.result, 'failure')")

    def test_check_unit_0_is_left_out_only_where_the_whole_unit_set_ran(self):
        """THIMSY_NANO_HOST=0 leaves check-unit-0 out of the Nano tree tests: only in the job that ran
        Nano's C++ suites before them, whose check-unit has all of check-unit-0's programs."""
        jobs = jobs_of(text_of(os.path.join(WORKFLOWS, "host-tests.yml")))
        found = 0
        for name, job in jobs.items():
            whole = False
            for step in steps_of(job):
                if re.search(r"(?m)^          THIMSY_NANO_HOST: 0\b", step):
                    found += 1
                    with self.subTest(job=name):
                        self.assertTrue(whole)
                whole |= bool(re.search(r"(?m)^          THIMSY_CXX_PART: nano$", step)
                              and re.search(r"(?m)^        run: tests/run\.sh cxx$", step))
        self.assertEqual(found, 1)
        makefile = text_of(os.path.join(util.ROOT, "nano", "test", "host", "Makefile"))
        self.assertIn("\nUNIT0_SELECTED := $(filter $(UNIT0_PROGRAMS),$(UNIT_SELECTED))\n", makefile)


if __name__ == "__main__":
    unittest.main()
