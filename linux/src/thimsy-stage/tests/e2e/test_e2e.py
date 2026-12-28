#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""thimsy-stage's shell end to end, with a fake session, a fake game and a fake cgroup tree.

The real binary runs with the launch channel on an inherited fd (--channel-fd), the game's cgroup
as a directory of plain files (--cgroup), stage.sock in a temporary directory (--sock), a fake
overlay (--overlay: a shell script that records its pid and sleeps) and the config store under a
temporary run dir (THIMSY_RUN_DIR, THIMSY_PERSIST_FILE). This test plays the session: it reads
"hello 1" and "spawn ...", starts the fake game with the fds it got, and answers "spawned <pid>"
with a pidfd. A plain file does not kill anything, so when the stage writes cgroup.kill the test
kills the fake game itself and writes "populated 0" into cgroup.events, as the kernel would.

The fake game (this file, run with --game) records every signal and RetroArch command it gets in a
log, answers GET_STATUS like RetroArch 1.22.2 on stdout, and pauses and quits on PAUSE_TOGGLE and
QUIT. As RetroArch does with its own defaults, one QUIT only shows "press again" and a second within
3 s quits; THIMSY_SAVE_ON_QUIT makes that quit print "THIMSY_STATE saved" (Thimsy's patch 0009), or
"THIMSY_STATE none" in "nostate" mode (a core without states). In "contentless" mode its first answer is RetroArch's "GET_STATUS CONTENTLESS", which has
no newline (command_get_status in command.c), and later answers are PLAYING or PAUSED. A game that is not
RetroArch never stops writing on stderr in "spew" mode. What it does on
SIGTERM is its last argument: "obey" (ends), "ignore", "save" (works for 3 s, then writes the end of its
save and ends, as Flycast's memory card) or "spin" (never ends, and looks busy). No root is
needed (the cgroup.freeze failure test skips as root, where a read-only file can still be written).

Run by `make e2e` (THIMSY_STAGE_BIN names the binary). Python 3.9+ (os.pidfd_open,
socket.send_fds), standard library only, Linux only.
"""

from __future__ import annotations

import json
import os
import signal
import socket
import subprocess
import sys
import tempfile
import time
import unittest

BIN = os.environ.get("THIMSY_STAGE_BIN", "")


# --- the fake game -------------------------------------------------------------------------------

SAVE_WHOLE = "head\nend\n"


QUIT_DELAY_S = 3.0   # RetroArch's QUIT_DELAY_USEC


def fake_game(log_path: str, retroarch: bool, on_term: str, modes=()) -> None:
    def note(line: str) -> None:
        with open(log_path, "a") as f:
            f.write(line + "\n")

    def on_signal(sig, _frame):
        note("signal %d" % sig)
        if sig != signal.SIGTERM or on_term == "ignore":
            return
        if on_term == "obey":
            sys.exit(0)
        with open(log_path + ".save", "w") as f:
            f.write("head\n")
            f.flush()
            end = time.monotonic() + 3
            while on_term == "spin" or time.monotonic() < end:
                busy = time.monotonic() + 0.05
                while time.monotonic() < busy:
                    pass
                time.sleep(0.05)
            f.write("end\n")
        sys.exit(0)

    signal.signal(signal.SIGTERM, on_signal)
    signal.signal(signal.SIGCONT, on_signal)
    note("started %d" % os.getpid())
    while "spew" in modes:
        os.write(2, b"a line of a game that never stops writing\n" * 1500)
    if not retroarch:
        while True:
            time.sleep(1)
    paused = False
    contentless_first = "contentless" in modes
    save_on_quit = False
    quit_at = None
    for line in sys.stdin:
        cmd = line.strip()
        note("cmd " + cmd)
        if cmd == "GET_STATUS" and contentless_first:
            contentless_first = False
            sys.stdout.write("GET_STATUS CONTENTLESS")   # no newline, as RetroArch 1.22.2
            sys.stdout.flush()
        elif cmd == "GET_STATUS":
            sys.stdout.write("GET_STATUS %s snes,game,crc32=0\n" % ("PAUSED" if paused else "PLAYING"))
            sys.stdout.flush()
        elif cmd == "PAUSE_TOGGLE":
            paused = not paused
        elif cmd == "THIMSY_SAVE_ON_QUIT":
            save_on_quit = True
        elif cmd == "QUIT":
            now = time.monotonic()
            if quit_at is None or now - quit_at >= QUIT_DELAY_S:
                quit_at = now
                note("press again")
                continue
            if save_on_quit:
                sys.stdout.write("half a line of the core's\nTHIMSY_STATE %s\n"
                                 % ("none" if "nostate" in modes else "saved"))
                sys.stdout.flush()
            sys.exit(0)
    while True:
        time.sleep(1)


# --- the harness ---------------------------------------------------------------------------------

def wait_for(pred, timeout=5.0, what="condition"):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        v = pred()
        if v:
            return v
        time.sleep(0.02)
    raise AssertionError("timed out waiting for " + what)


def read_text(path: str) -> str:
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return ""


def proc_state(pid: int):
    """["T"] stopped, ["Z"] ended and not yet reaped, [] gone."""
    return read_text("/proc/%d/stat" % pid).rpartition(")")[2].split()[:1]


def write_in_place(path: str, text: str) -> None:
    # cgroupfs changes a file in place; a rename would replace the inode the stage watches.
    with open(path, "r+") as f:
        f.seek(0)
        f.truncate()
        f.write(text)


class Stage:
    def __init__(self, test: unittest.TestCase, retroarch=False, ignore_term=False, overlay=True,
                 ra_modes=(), rescue=True, lease=False, close_grace_ms=None, spew=False, clean=False,
                 on_term="obey", tv=None, software=False):
        self.test = test
        self.retroarch = retroarch
        self.ra_modes = ra_modes
        self.on_term = "ignore" if ignore_term else on_term
        self.spew = spew
        self.tmp = tempfile.TemporaryDirectory(prefix="thimsy-stage-e2e-")
        d = self.tmp.name
        self.cg = os.path.join(d, "cgroup", "game")
        os.makedirs(self.cg)
        for name, text in (("cgroup.events", "populated 0\nfrozen 0\n"), ("cgroup.freeze", "0\n"),
                           ("cgroup.kill", ""), ("cgroup.procs", "")):
            with open(os.path.join(self.cg, name), "w") as f:
                f.write(text)
        self.run_dir = os.path.join(d, "props")
        self.log_dir = os.path.join(d, "log")
        self.sock = os.path.join(d, "stage.sock")
        self.overlay_hb = os.path.join(d, "overlay_hb")   # as the last game's overlay left it
        with open(self.overlay_hb, "wb") as f:
            f.write(bytes(64))
        self.game_log = os.path.join(d, "game-events.log")
        self.overlay_pids = os.path.join(d, "overlay.pids")
        self.rescue_pids = os.path.join(d, "rescue.pids")
        self.overlay_leases = os.path.join(d, "overlay.leases")
        self.lease_file = os.path.join(d, "lease")   # the lease's stand-in: any open file
        launch = {"definition": "retroarch" if retroarch else "ppsspp",
                  "kind": "retroarch" if retroarch else "standalone",
                  "rom": "/storage/roms/x/a.bin", "output": "DSI-1"}
        if close_grace_ms is not None:
            launch["close_grace_ms"] = close_grace_ms
        if clean:
            launch["close_clean"] = True
        self.launch = os.path.join(d, "launch.json")
        with open(self.launch, "w") as f:
            json.dump(launch, f)
        overlay_script = os.path.join(d, "overlay.sh")
        with open(overlay_script, "w") as f:
            # DUAL-1: what the overlay was given of a display lease: the variable and its fd 9.
            f.write("#!/bin/sh\necho $$ >> '%s'\n"
                    "echo \"$THIMSY_DRM_LEASE_FD $(readlink /proc/self/fd/9)\" >> '%s'\n"
                    "exec sleep 1000\n" % (self.overlay_pids, self.overlay_leases))
        os.chmod(overlay_script, 0o755)
        # thimsy-rescue's stand-in: its pid and the stage.sock it was given, then a sleep.
        rescue_script = os.path.join(d, "rescue.sh")
        with open(rescue_script, "w") as f:
            f.write("#!/bin/sh\necho \"$$ $THIMSY_STAGE_SOCK\" >> '%s'\nexec sleep 1000\n" % self.rescue_pids)
        os.chmod(rescue_script, 0o755)

        self.chan, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        env = dict(os.environ)
        env["THIMSY_RUN_DIR"] = self.run_dir
        env["THIMSY_PERSIST_FILE"] = os.path.join(d, "persist.props")
        env.pop("LIBGL_ALWAYS_SOFTWARE", None)
        if software:
            env["LIBGL_ALWAYS_SOFTWARE"] = "1"
        args = [BIN, "--display", "kms", "--def", launch["definition"], "--output", "DSI-1",
                "--channel-fd", str(child.fileno()), "--cgroup", self.cg, "--launch", self.launch,
                "--overlay", overlay_script if overlay else "none",
                "--rescue", rescue_script if rescue else "none", "--sock", self.sock,
                "--overlay-hb", self.overlay_hb,
                "--log-dir", self.log_dir, "--verbose"]
        if tv is None:
            args.append("--no-uevents")
        else:   # HDMI-A-1's status in a sysfs of the test's own: "connected" or "disconnected"
            connector = os.path.join(d, "sys", "class", "drm", "card0-HDMI-A-1")
            os.makedirs(connector)
            with open(os.path.join(connector, "status"), "w") as f:
                f.write(tv + "\n")
            args += ["--sysfs", os.path.join(d, "sys")]
        passed = [child.fileno()]
        lease_fd = -1
        if lease:
            lease_fd = os.open(self.lease_file, os.O_RDWR | os.O_CREAT | os.O_CLOEXEC, 0o644)
            args += ["--lease-fd", str(lease_fd)]
            passed.append(lease_fd)
        self.stderr = open(os.path.join(d, "stage.log"), "w")
        self.proc = subprocess.Popen(args, pass_fds=tuple(passed), env=env, stderr=self.stderr)
        child.close()
        if lease_fd >= 0:
            os.close(lease_fd)
        self.chan.settimeout(5)
        self.game = None

    # The session's half of the launch channel.
    def recv(self):
        msg, fds, _flags, _addr = socket.recv_fds(self.chan, 512, 4)
        return msg.decode(), fds

    def send(self, text: str, fds=()):
        if fds:
            socket.send_fds(self.chan, [text.encode()], list(fds))
        else:
            self.chan.send(text.encode())

    def join_cgroup(self):
        write_in_place(os.path.join(self.cg, "cgroup.procs"), "%d\n" % self.game.pid)
        write_in_place(os.path.join(self.cg, "cgroup.events"), "populated 1\nfrozen 0\n")

    def spawn(self, hello=True, joins_late=False):
        """Plays the session at a spawn: the launch's first (after "hello 1"), or, with hello False, a
        switch's next game (parity item 4), whose kind self.retroarch says. With joins_late the test calls
        join_cgroup itself, after `spawned`."""
        if hello:
            hello_msg, _ = self.recv()
            self.test.assertEqual(hello_msg, "hello 1")
        msg, fds = self.recv()
        names = msg.split()[1:]
        self.test.assertEqual(msg.split()[0], "spawn")
        self.test.assertEqual(len(names), len(fds))
        got = dict(zip(names, fds))
        if self.retroarch:
            self.test.assertEqual(names, ["stdin", "stdout", "stderr"])
        else:
            self.test.assertEqual(names, ["stderr"])
        stdin = got.get("stdin", subprocess.DEVNULL)
        stdout = got.get("stdout", got["stderr"])
        if self.retroarch:
            mode = "+".join(("ra",) + tuple(self.ra_modes))
        else:
            mode = "sdl+spew" if self.spew else "sdl"
        self.game = subprocess.Popen(
            [sys.executable, "-B", os.path.abspath(__file__), "--game", self.game_log,
             mode, self.on_term],
            stdin=stdin, stdout=stdout, stderr=got["stderr"], start_new_session=True)
        for fd in fds:
            os.close(fd)
        wait_for(lambda: "started" in read_text(self.game_log), what="the fake game")
        if not joins_late:
            self.join_cgroup()
        pidfd = os.pidfd_open(self.game.pid)
        self.send("spawned %d" % self.game.pid, [pidfd])
        os.close(pidfd)
        wait_for(lambda: "state=running" in self.verb("status"), what="state=running")

    def recv_until(self, wanted: str, timeout=5.0) -> str:
        """The channel's packets until one that is `wanted`, closing any fds that came with the others."""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            msg, fds = self.recv()
            for fd in fds:
                os.close(fd)
            if msg == wanted:
                return msg
        raise AssertionError("timed out waiting for %r on the channel" % wanted)

    def write_launch(self, retroarch: bool, definition: str, display: str = "kms") -> None:
        """launch.json for a switch's next game, as Nano's Linux launcher writes it before `next`."""
        launch = {"definition": definition, "kind": "retroarch" if retroarch else "standalone",
                  "rom": "/storage/roms/x/b.bin", "output": "DSI-1", "display": display}
        with open(self.launch + ".tmp", "w") as f:
            json.dump(launch, f)
        os.rename(self.launch + ".tmp", self.launch)

    def verb(self, text: str) -> str:
        c = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        c.settimeout(5)
        c.connect(self.sock)
        c.send(text.encode())
        reply = c.recv(512).decode()
        c.close()
        return reply

    def park(self):
        """Keep Running: the overlay's `park`. The kernel's `frozen 1` is there before it: the stage waits
        500 ms for it at most, less than a busy machine may take to run this test again."""
        write_in_place(os.path.join(self.cg, "cgroup.events"), "populated 1\nfrozen 1\n")
        self.test.assertEqual(self.verb("park"), "ok")
        self.recv_until("parked")

    def kill_game_as_the_kernel(self):
        """cgroup.kill was written: what the kernel does then."""
        if self.game and self.game.poll() is None:
            self.game.kill()
            self.game.wait()
        write_in_place(os.path.join(self.cg, "cgroup.events"), "populated 0\nfrozen 0\n")

    def game_events(self):
        return read_text(self.game_log).splitlines()

    def overlay_pid_list(self):
        return [int(x) for x in read_text(self.overlay_pids).split()]

    def rescue_list(self):
        """[(pid, THIMSY_STAGE_SOCK)] for every thimsy-rescue started."""
        return [(int(p), sock) for p, sock in (line.split() for line in read_text(self.rescue_pids).splitlines())]

    def key(self, name: str) -> str:
        return read_text(os.path.join(self.run_dir, name))

    def wait_exit(self, timeout=5.0) -> int:
        return self.proc.wait(timeout=timeout)

    def close(self):
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()
        if self.game and self.game.poll() is None:
            self.game.kill()
            self.game.wait()
        for pid in self.overlay_pid_list() + [p for p, _s in self.rescue_list()]:
            try:
                os.kill(pid, signal.SIGKILL)
            except OSError:
                pass
        self.chan.close()
        self.stderr.close()
        self.tmp.cleanup()


class StageE2E(unittest.TestCase):
    def setUp(self):
        if not BIN:
            self.skipTest("THIMSY_STAGE_BIN is not set")
        if not hasattr(os, "pidfd_open"):
            self.skipTest("needs Python 3.9 and Linux 5.3 (pidfd)")
        self.stages = []

    def tearDown(self):
        for s in self.stages:
            s.close()

    def start(self, **kw) -> Stage:
        s = Stage(self, **kw)
        self.stages.append(s)
        return s

    def test_start_writes_the_display_key_and_starts_the_overlay_first(self):
        s = self.start()
        wait_for(lambda: s.overlay_pid_list(), what="the overlay")
        s.spawn()
        self.assertEqual(read_text(os.path.join(s.run_dir, "sys.thimsy.stage.display")).strip(), "kms")

    def test_with_a_software_driver_the_game_waits_for_the_overlay(self):
        # The overlay's EGL opens the card there (CU-FIRST-BOOT-3): the first to open it is its master.
        s = self.start(software=True)
        wait_for(lambda: s.overlay_pid_list(), what="the overlay")
        self.assertEqual(s.recv(), ("hello 1", []))
        s.chan.settimeout(0.5)
        with self.assertRaises(socket.timeout):
            s.recv()
        s.chan.settimeout(5)
        self.assertEqual(s.verb("card-free"), "ok")
        s.spawn(hello=False)

    def test_close_now_kills_with_no_sigterm_and_the_stage_exits(self):
        s = self.start()
        s.spawn()
        self.assertEqual(s.verb("pause"), "ok")
        self.assertEqual(s.verb("close now"), "ok")
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1", what="cgroup.kill")
        self.assertFalse([e for e in s.game_events() if e.startswith("signal")],
                         "the game was signalled before the kill: %s" % s.game_events())
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)
        self.assertEqual(read_text(os.path.join(s.run_dir, "sys.thimsy.stage.display")), "")

    # ---- the clean close (CU-CLOSE58-1): Flycast's `close now` ----
    # The fake cgroup has no cpu.stat, so the stage reads the fake game's own processor time.

    def killed(self, s) -> bool:
        return read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1"

    def test_a_clean_close_now_waits_for_the_end_of_the_save(self):
        s = self.start(clean=True, on_term="save")
        s.spawn()
        t0 = time.monotonic()
        self.assertEqual(s.verb("close now"), "ok")
        wait_for(lambda: read_text(s.game_log + ".save") == "head\n", what="the save's head")
        s.send("close")   # a power-off meanwhile waits for the same close
        self.assertEqual(s.verb("close now"), "ok")
        self.assertIn("ladder=clean", s.verb("status"))
        self.assertEqual(s.game.wait(timeout=8), 0)
        self.assertGreaterEqual(time.monotonic() - t0, 2.9)
        self.assertEqual(read_text(s.game_log + ".save"), SAVE_WHOLE)
        self.assertEqual(s.game_events().count("signal %d" % signal.SIGTERM), 1)
        wait_for(lambda: self.killed(s), what="the sweep-up kill")   # what it forked goes with it
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)

    def test_a_clean_close_now_kills_one_that_does_nothing(self):
        s = self.start(clean=True, ignore_term=True)
        s.spawn()
        t0 = time.monotonic()
        self.assertEqual(s.verb("close now"), "ok")
        wait_for(lambda: self.killed(s), what="cgroup.kill")
        self.assertGreaterEqual(time.monotonic() - t0, 1.4)
        self.assertLess(time.monotonic() - t0, 4.5)   # not the total limit's 6 s
        self.assertEqual(s.game_events().count("signal %d" % signal.SIGTERM), 1)
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)

    def test_a_clean_close_now_kills_one_that_spins_after_six_seconds(self):
        s = self.start(clean=True, on_term="spin")
        s.spawn()
        t0 = time.monotonic()
        self.assertEqual(s.verb("close now"), "ok")
        wait_for(lambda: self.killed(s), timeout=12, what="cgroup.kill")
        self.assertGreaterEqual(time.monotonic() - t0, 5.9)
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)

    def test_a_clean_close_now_reads_the_whole_launchs_time_from_its_cgroup(self):
        # The main process idles while a child of it works: cpu.stat has both.
        s = self.start(clean=True, ignore_term=True)
        s.spawn()
        stat = os.path.join(s.cg, "cpu.stat")
        t0 = time.monotonic()
        used = 0

        def work(text_us):
            with open(stat + ".tmp", "w") as f:
                f.write("usage_usec %d\nuser_usec %d\nsystem_usec 0\n" % (text_us, text_us))
            os.rename(stat + ".tmp", stat)

        work(used)
        self.assertEqual(s.verb("close now"), "ok")
        while time.monotonic() - t0 < 2.5:
            used += 50000
            work(used)
            self.assertFalse(self.killed(s))
            time.sleep(0.1)
        wait_for(lambda: self.killed(s), what="cgroup.kill")
        self.assertGreaterEqual(time.monotonic() - t0, 3.8)   # 1.5 s after its last work
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)

    def test_a_clean_close_now_thaws_first_and_the_next_launch_waits(self):
        s = self.start(clean=True, on_term="save")
        s.spawn()
        s.send("freeze sleep")
        s.recv_until("frozen sleep")
        self.assertEqual(read_text(os.path.join(s.cg, "cgroup.freeze")).strip(), "1")
        self.assertEqual(s.verb("close now"), "ok")
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.freeze")).strip() == "0", what="the thaw")
        self.assertEqual(s.verb("close keep"), "ok")   # a game started over it
        self.assertIn("state=running", s.verb("status"))
        self.assertEqual(s.game.wait(timeout=8), 0)
        self.assertEqual(read_text(s.game_log + ".save"), SAVE_WHOLE)
        wait_for(lambda: self.killed(s), what="the sweep-up kill")
        s.kill_game_as_the_kernel()
        s.recv_until("between")
        self.assertEqual(s.verb("close"), "ok")
        self.assertEqual(s.wait_exit(timeout=10), 4)

    def test_close_runs_the_ladder(self):
        s = self.start(ignore_term=True)
        s.spawn()
        t0 = time.monotonic()
        self.assertEqual(s.verb("close"), "ok")
        wait_for(lambda: "signal %d" % signal.SIGTERM in s.game_events(), what="the first SIGTERM")
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1", timeout=10,
                 what="cgroup.kill")
        self.assertGreaterEqual(time.monotonic() - t0, 5.5)   # 3 s, then 3 s more
        self.assertGreaterEqual(s.game_events().count("signal %d" % signal.SIGTERM), 2)
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)

    def test_close_waits_the_grace_launch_json_gives(self):
        s = self.start(ignore_term=True, close_grace_ms=6000)
        s.spawn()
        self.assertIn(" close_ms=9000 ", s.verb("status"))
        t0 = time.monotonic()
        self.assertEqual(s.verb("close"), "ok")
        wait_for(lambda: s.game_events().count("signal %d" % signal.SIGTERM) >= 2, timeout=10,
                 what="the second SIGTERM")
        self.assertGreaterEqual(time.monotonic() - t0, 5.5)   # the default's kill would be out at 6 s
        self.assertEqual(read_text(os.path.join(s.cg, "cgroup.kill")).strip(), "")
        self.assertEqual(s.verb("close now"), "ok")
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)

    def end_the_game_from_outside(self, s):
        s.game.terminate()   # the game quits by itself (SIGTERM from outside the stage)
        s.game.wait()
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1",
                 what="cgroup.kill after the main process ended")
        s.kill_game_as_the_kernel()

    def test_the_game_exiting_ends_the_launch(self):
        s = self.start()
        s.spawn()
        self.assertEqual(s.verb("path a"), "ok")   # its first frame
        self.end_the_game_from_outside(s)
        self.assertEqual(s.wait_exit(), 0)

    def test_a_game_that_ends_without_a_frame_is_status_5(self):
        s = self.start()
        s.spawn()
        self.end_the_game_from_outside(s)
        self.assertEqual(s.wait_exit(), 5)

    def test_a_game_that_joins_its_cgroup_after_spawned_runs_on(self):
        # The session moves the game in before it answers `spawned`; where that write failed, the child joins
        # once its jail is set up.
        s = self.start()
        s.spawn(joins_late=True)
        self.assertEqual(s.verb("path a"), "ok")   # its first frame
        time.sleep(0.2)
        self.assertIn("state=running", s.verb("status"))
        s.join_cgroup()
        time.sleep(0.2)
        self.assertIn("state=running", s.verb("status"))
        write_in_place(os.path.join(s.cg, "cgroup.events"), "populated 0\nfrozen 0\n")
        self.assertEqual(s.wait_exit(), 0)

    def test_freeze_and_thaw_sleep_on_the_channel(self):
        s = self.start()
        s.spawn()
        s.send("freeze sleep")
        msg, _ = s.recv()
        self.assertEqual(msg, "frozen sleep")
        self.assertEqual(read_text(os.path.join(s.cg, "cgroup.freeze")).strip(), "1")
        self.assertIn("reasons=sleep", s.verb("status"))
        s.send("thaw sleep")
        msg, _ = s.recv()
        self.assertEqual(msg, "thawed sleep")
        self.assertEqual(read_text(os.path.join(s.cg, "cgroup.freeze")).strip(), "0")

    def test_an_unanswered_thaw_failure_does_not_fail_a_later_freeze(self):
        if hasattr(os, "geteuid") and os.geteuid() == 0:
            self.skipTest("root writes a read-only file")
        s = self.start(ignore_term=True)
        s.spawn()
        freeze = os.path.join(s.cg, "cgroup.freeze")
        s.send("freeze sleep")
        msg, _ = s.recv()
        self.assertEqual(msg, "frozen sleep")
        os.chmod(freeze, 0o444)
        self.assertEqual(s.verb("close"), "ok")   # the close thaws: that write fails, with no answer
        wait_for(lambda: "thaw failed" in read_text(s.stderr.name), what="the failed thaw")
        os.chmod(freeze, 0o644)
        s.send("freeze sleep")
        msg, _ = s.recv()
        self.assertEqual(msg, "frozen sleep")
        self.assertEqual(read_text(freeze).strip(), "1")

    def test_freeze_is_refused_on_stage_sock(self):
        s = self.start()
        s.spawn()
        self.assertTrue(s.verb("freeze sleep").startswith("error"))
        self.assertEqual(read_text(os.path.join(s.cg, "cgroup.freeze")).strip(), "0")

    def test_a_crashed_overlay_is_restarted(self):
        s = self.start()
        s.spawn()
        first = wait_for(lambda: s.overlay_pid_list(), what="the overlay")[0]
        self.assertFalse(os.path.exists(s.overlay_hb))   # the last game's heartbeat went before this overlay
        with open(s.overlay_hb, "wb") as f:              # its own, which tells thimsy-rescue that it died
            f.write(bytes(64))
        os.kill(first, signal.SIGKILL)
        pids = wait_for(lambda: len(s.overlay_pid_list()) >= 2 and s.overlay_pid_list(), timeout=3,
                        what="the overlay's restart")
        self.assertNotEqual(pids[1], first)
        self.assertTrue(os.path.exists(s.overlay_hb))

    def test_the_overlay_inherits_the_second_screens_lease_each_time_it_starts(self):
        s = self.start(lease=True)
        s.spawn()
        first = wait_for(lambda: s.overlay_pid_list(), what="the overlay")[0]
        lines = wait_for(lambda: read_text(s.overlay_leases).splitlines(), what="the overlay's lease")
        self.assertEqual(lines[0], "9 " + s.lease_file)
        os.kill(first, signal.SIGKILL)
        lines = wait_for(lambda: len(read_text(s.overlay_leases).splitlines()) >= 2
                         and read_text(s.overlay_leases).splitlines(), timeout=3, what="the restart's lease")
        self.assertEqual(lines[1], "9 " + s.lease_file)

    def test_without_a_lease_the_overlay_gets_none(self):
        s = self.start()
        s.spawn()
        lines = wait_for(lambda: read_text(s.overlay_leases).splitlines(), what="the overlay")
        self.assertNotIn(s.lease_file, lines[0])
        self.assertTrue(lines[0].startswith(" "), lines[0])   # no THIMSY_DRM_LEASE_FD

    def test_a_silent_menu_is_reset_by_the_heartbeat_watchdog(self):
        s = self.start()
        s.spawn()
        wait_for(lambda: s.overlay_pid_list(), what="the overlay")
        self.assertEqual(s.verb("pause"), "ok")
        self.assertEqual(s.verb("heartbeat"), "ok")
        pids = wait_for(lambda: len(s.overlay_pid_list()) >= 2 and s.overlay_pid_list(), timeout=4,
                        what="the overlay's reset")
        self.assertEqual(len(pids), 2)
        status = s.verb("status")
        self.assertIn("reasons=none", status)
        self.assertIn("heartbeat=off", status)
        self.assertIsNone(s.game.poll())   # the game keeps running

    def test_the_rescue_starts_beside_the_overlay_and_ends_with_the_launch(self):
        s = self.start()
        s.spawn()
        (pid, sock), = wait_for(lambda: s.rescue_list(), what="thimsy-rescue")
        self.assertEqual(sock, s.sock)   # it reaches the stage's verbs
        self.assertEqual(s.key("sys.gammaos.nano.rescue_active"), "0")
        # The service state the overlay reads before it leaves a raise to the CPU Quick Menu.
        wait_for(lambda: s.key("init.svc.nano-rescue") == "running", what="the rescue's service state")
        self.assertIn("rescue=%d" % pid, s.verb("status"))
        self.assertEqual(s.verb("pause rescue"), "ok")   # thimsy-rescue's own reason
        self.assertIn("reasons=rescue", s.verb("status"))
        self.assertEqual(s.verb("close now"), "ok")
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1", what="cgroup.kill")
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)
        self.assertFalse(os.path.exists("/proc/%d" % pid))   # stopped and reaped before the stage exited
        self.assertEqual(s.key("init.svc.nano-rescue"), "stopped")

    def test_the_overlay_waits_while_the_cpu_menu_is_up(self):
        s = self.start()
        s.spawn()
        first = wait_for(lambda: s.overlay_pid_list(), what="the overlay")[0]
        wait_for(lambda: s.rescue_list(), what="thimsy-rescue")
        self.assertEqual(s.verb("rescue-active 1"), "ok")
        self.assertIn("rescue-active=1", s.verb("status"))
        os.kill(first, signal.SIGKILL)
        time.sleep(1.6)   # a crash is restarted after 1 s
        self.assertEqual(s.overlay_pid_list(), [first])
        self.assertEqual(s.verb("rescue-active 0"), "ok")
        wait_for(lambda: len(s.overlay_pid_list()) >= 2, timeout=2, what="the overlay's restart")

    def cpu_menu_over_a_stuck_overlay(self, **kw):
        """Both menus up as they are when the overlay hangs: the pids of the overlay and thimsy-rescue."""
        s = self.start(**kw)
        s.spawn()
        overlay = wait_for(lambda: s.overlay_pid_list(), what="the overlay")[0]
        (rescue, _sock), = wait_for(lambda: s.rescue_list(), what="thimsy-rescue")
        self.assertEqual(s.verb("pause"), "ok")
        self.assertEqual(s.verb("rescue-active 1"), "ok")
        self.assertEqual(s.verb("pause rescue"), "ok")
        return s, overlay, rescue

    def gone(self, pid: int) -> bool:
        return not os.path.exists("/proc/%d" % pid)

    # CU-CLOSE58-6: the hook holds the game until both menus' sockets are closed, so they end first.
    def test_a_power_action_in_the_cpu_menu_ends_both_menus_and_the_save_is_whole(self):
        s, overlay, rescue = self.cpu_menu_over_a_stuck_overlay(clean=True, on_term="save", close_grace_ms=5000)
        s.send("close")   # Session::power()
        wait_for(lambda: self.gone(overlay) and self.gone(rescue), timeout=2, what="both menus' ends")
        self.assertEqual(s.key("sys.gammaos.nano.show_overlay"), "0")
        self.assertIsNone(s.game.poll())   # the game still writes
        s.game.wait(timeout=6)
        self.assertEqual(read_text(s.game_log + ".save"), SAVE_WHOLE)
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)
        self.assertEqual(len(s.overlay_pid_list()), 1)   # neither was started again
        self.assertEqual(len(s.rescue_list()), 1)

    def test_close_game_in_the_cpu_menu_ends_both_menus_and_the_save_is_whole(self):
        s, overlay, rescue = self.cpu_menu_over_a_stuck_overlay(clean=True, on_term="save")
        self.assertEqual(s.verb("close now"), "ok")
        wait_for(lambda: self.gone(overlay) and self.gone(rescue), timeout=2, what="both menus' ends")
        s.game.wait(timeout=6)
        self.assertEqual(read_text(s.game_log + ".save"), SAVE_WHOLE)
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)

    def test_a_rescue_that_dies_with_its_menu_up_clears_the_key_and_is_restarted(self):
        s = self.start()
        s.spawn()
        (first, _sock), = wait_for(lambda: s.rescue_list(), what="thimsy-rescue")
        self.assertEqual(s.verb("rescue-active 1"), "ok")
        write_in_place(os.path.join(s.run_dir, "sys.gammaos.nano.rescue_active"), "1")   # as the rescue does
        self.assertEqual(s.verb("pause rescue"), "ok")
        os.kill(first, signal.SIGKILL)
        wait_for(lambda: s.key("sys.gammaos.nano.rescue_active") == "0", what="rescue_active cleared")
        status = s.verb("status")
        self.assertNotIn("rescue-active=1", status)
        self.assertIn("reasons=none", status)   # the hold it left is dropped: no menu could resume the game
        wait_for(lambda: len(s.rescue_list()) >= 2, timeout=3, what="the rescue's restart")
        wait_for(lambda: s.key("init.svc.nano-rescue") == "running", what="the restart's service state")

    def test_what_a_child_sent_before_it_died_is_taken_before_its_end(self):
        # The rescue pauses the game for its menu and crashes before the stage runs again. The stage is
        # stopped meanwhile, so it finds the verbs and the exit together.
        s = self.start()
        s.spawn()
        (first, _sock), = wait_for(lambda: s.rescue_list(), what="thimsy-rescue")
        wait_for(lambda: s.key("init.svc.nano-rescue") == "running", what="the rescue's service state")
        s.proc.send_signal(signal.SIGSTOP)
        wait_for(lambda: proc_state(s.proc.pid) == ["T"], what="the stage to stop")
        for verb in ("rescue-active 1", "pause rescue"):
            c = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
            c.connect(s.sock)
            c.send(verb.encode())
            c.close()   # as GamePause.cpp's sendStageVerb: no wait for the answer
        os.kill(first, signal.SIGKILL)
        wait_for(lambda: proc_state(first) == ["Z"], what="the rescue's end")
        s.proc.send_signal(signal.SIGCONT)
        wait_for(lambda: len(s.rescue_list()) >= 2, timeout=3, what="the rescue's restart")
        status = s.verb("status")
        self.assertIn("reasons=none", status)   # no hold is left with no menu to end it
        self.assertNotIn("rescue-active=1", status)

    def test_a_client_that_sends_many_verbs_and_goes_loses_none(self):
        # More than the stage takes at one wake (kMaxPerWake), all there with the client's end.
        s = self.start()
        s.spawn()
        s.proc.send_signal(signal.SIGSTOP)
        wait_for(lambda: proc_state(s.proc.pid) == ["T"], what="the stage to stop")
        c = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        c.connect(s.sock)
        c.setblocking(False)   # with a timeout Python waits for the kernel's "writable" first, which ends at a quarter of the buffer
        for verb in ["status"] * 80 + ["pause"]:
            c.send(verb.encode())
        c.close()
        s.proc.send_signal(signal.SIGCONT)
        wait_for(lambda: "reasons=menu" in s.verb("status"), what="the last verb")

    def test_a_game_that_never_stops_writing_is_closed_and_its_log_stays_small(self):
        s = self.start(spew=True)
        s.spawn()
        logs = [os.path.join(s.log_dir, name) for name in ("game.log", "game.log.1")]
        wait_for(lambda: os.path.exists(logs[1]), timeout=20, what="the log's older half")
        self.assertEqual(s.verb("close"), "ok")
        wait_for(lambda: "signal %d" % signal.SIGTERM in s.game_events(), what="the ladder's SIGTERM")
        s.game.wait(timeout=5)
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1", what="cgroup.kill")
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)
        for path in logs:
            self.assertLess(os.path.getsize(path), 1024 * 1024 + 4096)

    def test_no_rescue_without_the_overlay(self):
        s = self.start(overlay=False)
        s.spawn()
        self.assertNotIn("rescue=", s.verb("status"))
        self.assertEqual(s.rescue_list(), [])

    def test_retroarch_is_paused_and_resumed_by_its_status(self):
        s = self.start(retroarch=True)
        s.spawn()
        self.assertEqual(s.verb("pause"), "ok")
        wait_for(lambda: "cmd PAUSE_TOGGLE" in s.game_events(), what="PAUSE_TOGGLE")
        self.assertEqual(s.game_events().count("cmd GET_STATUS"), 1)
        wait_for(lambda: "toggled=1" in s.verb("status"), what="toggled=1")
        self.assertEqual(s.verb("resume"), "ok")
        wait_for(lambda: s.game_events().count("cmd PAUSE_TOGGLE") == 2, what="PAUSE_TOGGLE back")
        self.assertEqual(s.game_events().count("cmd GET_STATUS"), 2)

    def test_retroarch_contentless_with_no_newline_still_counts_as_an_answer(self):
        s = self.start(retroarch=True, ra_modes=("contentless",))
        s.spawn()
        self.assertEqual(s.verb("pause"), "ok")   # answered CONTENTLESS with no newline: no toggle
        wait_for(lambda: "RetroArch CONTENTLESS: not toggled" in read_text(s.stderr.name),
                 what="the CONTENTLESS answer")
        self.assertNotIn("cmd PAUSE_TOGGLE", s.game_events())
        self.assertEqual(s.verb("resume"), "ok")
        self.assertEqual(s.verb("pause"), "ok")   # now PLAYING: the answer is neither glued nor late
        wait_for(lambda: "cmd PAUSE_TOGGLE" in s.game_events(), what="PAUSE_TOGGLE")
        self.assertEqual(s.game_events().count("cmd GET_STATUS"), 2)
        wait_for(lambda: "toggled=1" in s.verb("status"), what="toggled=1")

    def test_retroarch_closes_with_quit(self):
        s = self.start(retroarch=True)
        s.spawn()
        self.assertEqual(s.verb("ra SAVE_STATE"), "ok")
        self.assertEqual(s.verb("close"), "ok")
        wait_for(lambda: "cmd QUIT" in s.game_events(), what="QUIT")
        self.assertIn("cmd SAVE_STATE", s.game_events())
        s.game.wait(timeout=5)
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1", what="cgroup.kill")
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)

    def test_a_session_close_retroarch_quits_on_reports_closed_graceful(self):
        """parity-07: the session's `close` on the launch channel; RetroArch quits on QUIT (its main
        process ends first, then the stage sweeps the cgroup), and the stage sends `closed graceful`
        on the channel before it exits."""
        s = self.start(retroarch=True)
        s.spawn()
        self.assertEqual(self.closed_after(s, "close"), ["closed graceful"])
        # RetroArch's own default asks for a second press: the stage sent one, well before its SIGTERM.
        self.assertIn("press again", s.game_events())
        self.assertNotIn("signal %d" % signal.SIGTERM, s.game_events())
        self.assertNotIn("cmd THIMSY_SAVE_ON_QUIT", s.game_events())   # an ordinary close writes no state

    def closed_after(self, s, packet=None):
        """The session sends `packet`; the game ends and the kernel sweeps up: the stage's `closed ...`."""
        if packet:
            s.send(packet)
        wait_for(lambda: "cmd QUIT" in s.game_events(), what="QUIT")
        s.game.wait(timeout=5)
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1", what="the sweep-up kill")
        s.kill_game_as_the_kernel()
        got = []
        while True:
            try:
                msg, fds = s.recv()
            except (socket.timeout, OSError):
                break
            for fd in fds:
                os.close(fd)
            if not msg:
                break
            got.append(msg)
        self.assertEqual(s.wait_exit(), 0)
        return [m for m in got if m.startswith("closed")]

    def test_a_close_save_reports_the_state_retroarch_wrote(self):
        """CU-AUTOSAVE-OFF-2: the line is RetroArch's last, printed as it ends, so its end and the line can
        reach the stage together."""
        for modes, wanted in (((), "closed graceful saved"), (("nostate",), "closed graceful")):
            with self.subTest(modes=modes):
                s = self.start(retroarch=True, ra_modes=modes)
                s.spawn()
                self.assertEqual(self.closed_after(s, "close save"), [wanted])
                events = s.game_events()
                self.assertLess(events.index("cmd THIMSY_SAVE_ON_QUIT"), events.index("cmd QUIT"))

    def test_the_state_line_is_read_before_the_end_is_acted_on(self):
        """The stage stands still while RetroArch prints its line and ends: both wait for it at once."""
        s = self.start(retroarch=True)
        s.spawn()
        s.send("close save")
        wait_for(lambda: "press again" in s.game_events(), what="the first QUIT")
        os.kill(s.proc.pid, signal.SIGSTOP)
        try:
            pipe = os.open("/proc/%d/fd/0" % s.game.pid, os.O_WRONLY)
            os.write(pipe, b"QUIT\n")   # the second press, with the stage stopped
            os.close(pipe)
            s.game.wait(timeout=5)
        finally:
            os.kill(s.proc.pid, signal.SIGCONT)
        self.assertEqual(self.closed_after(s), ["closed graceful saved"])

    def test_a_session_close_now_reports_nothing(self):
        s = self.start(retroarch=True)
        s.spawn()
        s.send("close now")
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1", what="cgroup.kill")
        s.kill_game_as_the_kernel()
        got = []
        while True:
            try:
                msg, fds = s.recv()
            except (socket.timeout, OSError):
                break
            for fd in fds:
                os.close(fd)
            if not msg:
                break
            got.append(msg)
        self.assertEqual(s.wait_exit(), 0)
        self.assertEqual([m for m in got if m.startswith("closed")], [])

    def test_sigterm_to_the_stage_closes_the_game(self):
        s = self.start()
        s.spawn()
        s.proc.send_signal(signal.SIGTERM)
        wait_for(lambda: "signal %d" % signal.SIGTERM in s.game_events(), what="the game's SIGTERM")
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1", what="cgroup.kill")
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)

    def test_a_failed_spawn_ends_the_stage(self):
        s = self.start(overlay=False)
        s.recv()   # hello
        msg, fds = s.recv()
        for fd in fds:
            os.close(fd)
        s.send("spawn-failed no such definition")
        self.assertEqual(s.wait_exit(), 1)
        self.assertEqual(s.overlay_pid_list(), [])   # --overlay none: no overlay was started

    def test_path_none_is_logged_as_a_miss(self):
        s = self.start()
        s.spawn()
        self.assertEqual(s.verb("path none static binary"), "ok")
        self.assertIn("path=none", s.verb("status"))
        wait_for(lambda: "hook miss: persist.thimsy.overlay.miss.ppsspp." in read_text(s.stderr.name),
                 what="the miss line")

    def test_the_first_frame_and_the_start_reach_the_launch_guards_keys(self):
        # C3 (DECISIONS.md CU-W40-C3): the start on CLOCK_BOOTTIME, then the definition once the
        # hook's first `path` came; Nano's Linux LaunchWatch reads them.
        before_ms = int(time.clock_gettime(time.CLOCK_BOOTTIME) * 1000)
        s = self.start()
        s.spawn()
        start_ms = int(s.key("sys.thimsy.game.start_ms"))
        boot_ms = int(time.clock_gettime(time.CLOCK_BOOTTIME) * 1000)
        self.assertGreaterEqual(start_ms, before_ms)
        self.assertLessEqual(start_ms, boot_ms)
        self.assertEqual(s.key("sys.thimsy.game.drawn"), "")
        self.assertEqual(s.verb("path none no-hook"), "ok")   # the overlay's own report: no frame
        self.assertEqual(s.key("sys.thimsy.game.drawn"), "")
        self.assertEqual(s.verb("path a"), "ok")
        wait_for(lambda: s.key("sys.thimsy.game.drawn") == "ppsspp", what="the drawn key")
        self.assertEqual(s.verb("close now"), "ok")
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)
        self.assertEqual(s.key("sys.thimsy.game.drawn"), "")
        self.assertEqual(s.key("sys.thimsy.game.start_ms"), "")

    # ---- parity item 4: close keep, Between, next ----

    def test_close_keep_and_next_start_the_next_game_under_the_same_stage(self):
        s = self.start(retroarch=True)
        wait_for(lambda: s.overlay_pid_list(), what="the overlay")
        s.spawn()
        overlay = s.overlay_pid_list()
        self.assertEqual(s.verb("path a"), "ok")
        wait_for(lambda: s.key("sys.thimsy.game.drawn") == "retroarch", what="the drawn key")
        self.assertEqual(s.verb("close keep"), "ok")
        wait_for(lambda: "cmd QUIT" in s.game_events(), what="QUIT")   # the save ladder's first step
        s.game.wait(timeout=5)
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1", what="cgroup.kill")
        s.kill_game_as_the_kernel()
        s.recv_until("between")
        self.assertIn("state=between", s.verb("status"))
        self.assertEqual(s.key("sys.thimsy.game.drawn"), "")
        self.assertEqual(s.proc.poll(), None)            # the launch goes on
        self.assertEqual(s.overlay_pid_list(), overlay)  # the same overlay, kept and not restarted
        os.kill(overlay[0], 0)
        # The next game: another definition and kind, read from launch.json at `next`.
        s.write_launch(retroarch=False, definition="ppsspp")
        s.retroarch = False
        open(s.game_log, "w").close()
        s.send("next")
        s.spawn(hello=False)
        self.assertEqual(s.verb("path a"), "ok")
        wait_for(lambda: s.key("sys.thimsy.game.drawn") == "ppsspp", what="the next game's drawn key")
        self.assertEqual(s.overlay_pid_list(), overlay)
        # Its close is the standalone ladder (SIGTERM), and it ends the launch as usual.
        self.assertEqual(s.verb("close now"), "ok")
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1", what="cgroup.kill")
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)

    def test_next_while_a_game_runs_is_refused_and_leaves_it_alone(self):
        s = self.start(retroarch=True)
        s.spawn()
        s.write_launch(retroarch=False, definition="ppsspp")
        s.send("next")
        s.recv_until("next-failed not-between")
        self.assertIn("state=running", s.verb("status"))
        # RetroArch's pipes are still the stage's: a command reaches the game.
        self.assertEqual(s.verb("ra SAVE_STATE"), "ok")
        wait_for(lambda: "cmd SAVE_STATE" in s.game_events(), what="SAVE_STATE through the kept pipe")
        self.assertIsNone(s.game.poll())

    def test_a_close_between_games_ends_the_switch_with_status_4(self):
        s = self.start(retroarch=True)
        s.spawn()
        self.assertEqual(s.verb("close keep"), "ok")
        wait_for(lambda: "cmd QUIT" in s.game_events(), what="QUIT")
        s.game.wait(timeout=5)
        wait_for(lambda: read_text(os.path.join(s.cg, "cgroup.kill")).strip() == "1", what="cgroup.kill")
        s.kill_game_as_the_kernel()
        s.recv_until("between")
        self.assertEqual(s.verb("close"), "ok")   # in Between, a close ends the launch at once
        self.assertEqual(s.wait_exit(timeout=10), 4)

    # ---- Keep Running (parity item 19): park, unpark, lease ----

    def test_a_parked_game_comes_back_with_its_new_lease_and_its_menus(self):
        s = self.start()
        s.spawn()
        overlay = wait_for(lambda: s.overlay_pid_list(), what="the overlay")[0]
        (rescue, _sock), = wait_for(lambda: s.rescue_list(), what="thimsy-rescue")
        s.park()
        freeze = os.path.join(s.cg, "cgroup.freeze")
        self.assertEqual(read_text(freeze).strip(), "1")
        self.assertFalse(os.path.exists(s.sock))   # the next launch's stage serves it
        self.assertEqual(s.key("sys.thimsy.stage.display"), "")
        wait_for(lambda: self.gone(overlay) and self.gone(rescue), timeout=2, what="both menus' ends")

        lease = os.open(s.lease_file, os.O_RDWR | os.O_CREAT | os.O_CLOEXEC, 0o644)
        s.send("unpark HDMI-A-1 90", [lease])
        os.close(lease)
        s.recv_until("unparked")
        write_in_place(os.path.join(s.cg, "cgroup.events"), "populated 1\nfrozen 0\n")
        self.assertEqual(read_text(freeze).strip(), "0")
        self.assertEqual(s.key("sys.thimsy.stage.display").strip(), "kms")
        with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as c:   # as the game's plane hook
            c.settimeout(5)
            c.connect(s.sock)
            c.send(b"lease")
            msg, fds, _flags, _addr = socket.recv_fds(c, 512, 4)
        files = [os.readlink("/proc/self/fd/%d" % fd) for fd in fds]
        for fd in fds:
            os.close(fd)
        self.assertEqual(msg.decode(), "lease 90")
        self.assertEqual(files, [s.lease_file])
        self.assertEqual(s.verb("lease shown"), "ok")
        wait_for(lambda: len(s.overlay_pid_list()) == 2 and len(s.rescue_list()) == 2, what="both menus' new starts")
        self.assertFalse([e for e in s.game_events() if e.startswith("signal")])
        self.assertEqual(s.verb("close now"), "ok")
        wait_for(lambda: self.killed(s), what="cgroup.kill")
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)

    def test_a_parked_game_that_is_closed_leaves_the_next_launch_its_stage_sock(self):
        # Without it the game in front would have no Quick Menu that can pause or close it.
        s = self.start()
        s.spawn()
        s.park()
        with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as front:
            front.bind(s.sock)   # the next launch's stage
            front.listen(1)
            s.send("close")      # the session closes the parked one
            wait_for(lambda: "signal %d" % signal.SIGTERM in s.game_events(), what="the ladder's SIGTERM")
            self.assertEqual(read_text(os.path.join(s.cg, "cgroup.freeze")).strip(), "0")   # thawed: it can save
            s.game.wait(timeout=5)
            wait_for(lambda: self.killed(s), what="the sweep-up kill")
            s.kill_game_as_the_kernel()
            self.assertEqual(s.wait_exit(), 0)
            with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as c:
                c.connect(s.sock)

    def test_a_game_resumed_on_a_tv_that_is_gone_is_closed_with_its_save(self):
        # The TV was pulled after the session leased it: no uevent comes any more, only its state says so.
        s = self.start(tv="disconnected")
        s.spawn()
        s.park()
        t0 = time.monotonic()
        s.send("unpark HDMI-A-1 0")
        s.recv_until("unparked")
        wait_for(lambda: "signal %d" % signal.SIGTERM in s.game_events(), what="the unplug's SIGTERM")
        self.assertGreaterEqual(time.monotonic() - t0, 1.9)
        s.game.wait(timeout=5)
        wait_for(lambda: self.killed(s), what="the sweep-up kill")
        s.kill_game_as_the_kernel()
        self.assertEqual(s.wait_exit(), 0)


if __name__ == "__main__":
    if len(sys.argv) >= 5 and sys.argv[1] == "--game":
        kind, *modes = sys.argv[3].split("+")
        fake_game(sys.argv[2], kind == "ra", sys.argv[4], modes)
        sys.exit(0)
    unittest.main()
