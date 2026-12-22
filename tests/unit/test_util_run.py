"""tests/util.py run(): a program past its timeout is killed with every process it started, and the
timeout's message says what the kill found (a D-state hang is the one thing to stop for). And rmtree()."""
import os
import stat
import subprocess
import sys
import time
import unittest
from unittest import mock

from tests import util


def state_of(pid):
    """PID's state letter (/proc/PID/stat), or None when it is gone."""
    try:
        with open(f"/proc/{pid}/stat", encoding="utf-8", errors="replace") as f:
            line = f.read()
    except OSError:
        return None
    return line[line.rindex(")") + 2:].split()[0]


@unittest.skipUnless(hasattr(os, "killpg") and os.path.isdir("/proc"), "needs Linux process groups")
class RunTimeoutTest(util.TestCase):
    def test_a_timeout_says_it_was_killed(self):
        with self.assertRaises(subprocess.TimeoutExpired) as cm:
            util.run([sys.executable, "-I", "-c", "import time; time.sleep(30)"], timeout=0.5)
        self.assertIsInstance(cm.exception, util.RunTimeout)
        self.assertIn("timed out after 0.5 seconds", str(cm.exception))
        self.assertIn("killed with its process group", str(cm.exception))

    def test_the_programs_it_started_go_too(self):
        # A helper the program started keeps its output pipes open: killing only the program left
        # it running and made run() wait the whole KILL_WAIT.
        pidfile = self.path("helper.pid")
        script = ("import subprocess, sys, time\n"
                  "p = subprocess.Popen([sys.executable, '-I', '-c', 'import time; time.sleep(60)'])\n"
                  f"open({pidfile!r}, 'w').write(str(p.pid))\n"
                  "time.sleep(60)\n")
        start = time.monotonic()
        with self.assertRaises(util.RunTimeout):
            util.run([sys.executable, "-I", "-c", script], timeout=2)
        self.assertLess(time.monotonic() - start, 15)
        with open(pidfile) as f:
            helper = int(f.read())
        # Killed ("Z"), then reaped by its new parent ("X" while the kernel drops it, then gone).
        for _ in range(50):
            state = state_of(helper)
            if state in (None, "Z", "X"):
                break
            time.sleep(0.1)
        self.assertIn(state, (None, "Z", "X"), "the helper is still running")

    def test_output_held_open_outside_the_group_is_not_called_d_state(self):
        # A helper in a session of its own escapes the kill and holds the pipes for 3 s; run() stops
        # waiting after KILL_WAIT and says no process of the program was in D state.
        script = ("import subprocess, sys, time\n"
                  "subprocess.Popen([sys.executable, '-I', '-c', 'import time; time.sleep(3)'],"
                  " start_new_session=True)\n"
                  "time.sleep(60)\n")
        with mock.patch.object(util, "KILL_WAIT", 0.5):
            with self.assertRaises(util.RunTimeout) as cm:
                util.run([sys.executable, "-I", "-c", script], timeout=1)
        message = str(cm.exception)
        self.assertIn("output still open", message)
        self.assertIn("none in D state", message)
        self.assertNotIn("possibly in D state", message)

    def test_d_state_is_named(self):
        # What the message says when a process of the program is stuck in the kernel (faked: a
        # real one can't be made here).
        script = ("import subprocess, sys, time\n"
                  "subprocess.Popen([sys.executable, '-I', '-c', 'import time; time.sleep(3)'],"
                  " start_new_session=True)\n"
                  "time.sleep(60)\n")
        with mock.patch.object(util, "KILL_WAIT", 0.5), \
                mock.patch.object(util, "_group_states", lambda pgid: {pgid: "D"}):
            with self.assertRaises(util.RunTimeout) as cm:
                util.run([sys.executable, "-I", "-c", script], timeout=1)
        self.assertRegex(str(cm.exception), r"pid [0-9]+ in D state \(stuck in the kernel\); look before")


@unittest.skipIf(os.name == "nt" or (hasattr(os, "geteuid") and os.geteuid() == 0),
                 "folder permissions stop neither Windows nor root")
class RmtreeTest(util.TestCase):
    def test_locked_folders_go_and_the_parent_keeps_its_mode(self):
        for locked in ("top", "top/sub", "top/sub/deep"):
            self.write("parent/top/sub/deep/file", "x")
            self.write("parent/top/sub/file", "x")
            os.chmod(self.path("parent", locked), 0)
            os.chmod(self.path("parent"), 0o700)
            util.rmtree(self.path("parent", "top"))
            self.assertFalse(os.path.lexists(self.path("parent", "top")), locked)
            self.assertEqual(stat.S_IMODE(os.stat(self.path("parent")).st_mode), 0o700, locked)


if __name__ == "__main__":
    unittest.main()
