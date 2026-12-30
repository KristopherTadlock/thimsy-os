#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""thimsy-session's launches end to end, on fake hardware (SESSION-LAUNCH; linux/docs/session.md,
"Launches"; docs/linux/overlay.md 4.4).

The real binary runs as in test_e2e.py (`--root R --fake-hw --tooldir T`), with a Nano that writes
/run/thimsy/launch.json and the request `launch`, then exits, as LAUNCH-NANO's launcher does. With a
fake thimsy-stage (Python, speaking the launch channel on fd 3) the session holds Nano, makes the
launch's cgroups under R/sys/fs/cgroup/thimsy (plain directories on fake hardware), starts the stage,
forks the game at its `spawn` with the stage's stderr pipe and the game environment, writes the keys,
routes a sleep's freeze and thaw through the stage, and after the game and the stage end runs
cgroup.kill, removes the cgroups and starts Nano again. Without the stage it forks the game itself.
A launch whose definition does not exist is refused, and Nano comes back at once. One asked for while the
session mounts a drive goes on like any other.

Run by `make check` after test_e2e.py (THIMSY_SESSION_BIN names the binary). Python 3.8+, standard
library only.
"""

from __future__ import annotations

import json
import os
import signal
import unittest

from test_e2e import (BASIC_DATA, CARD1_TABLE, NANO_SETS, SLOT1, TOOL, Root, SessionCase, exfat_image, gpt_image,
                      wait_for)

# A Nano that launches through the session: its first run writes launch.json and the request, then
# exits 0; later runs stay. LAUNCH_DEF names the definition (a file under the tree's definitions).
NANO_REQUESTS = TOOL + r"""R=$THIMSY_ROOT
""" + NANO_SETS + r"""n=$(cat "$R/nano.runs" 2>/dev/null || echo 0)
n=$((n + 1))
echo "$n" > "$R/nano.runs"
if [ "$n" = 1 ]; then
	printf '{"version": 1, "definition": "%s", "argv": ["%s/fake-game", "/storage/G/a.rom"], "env": {"LANG": "en_US.UTF-8"}, "rom": "/storage/G/a.rom"}\n' \
		"$(cat "$R/launch.def")" "$THIMSY_TOOLDIR" > "$R/run/thimsy/.launch.json.tmp"
	mv "$R/run/thimsy/.launch.json.tmp" "$R/run/thimsy/launch.json"
	set_prop sys.gammaos.nano.app_launched 1
	set_prop sys.thimsy.session.request "1:launch"
	exit 0
fi
exec sleep 1000
"""

# The game: notes its environment, says something on stderr (the stage's pipe), and waits.
FAKE_GAME = r"""#!/bin/sh
echo "fake-game $* SDL_VIDEODRIVER=${SDL_VIDEODRIVER-unset} OVERLAY=${THIMSY_OVERLAY_SOCK-unset} GALLIUM=${GALLIUM_DRIVER-unset} LIBGL=${LIBGL_ALWAYS_SOFTWARE-unset} LANG=${LANG-unset}" >> "$THIMSY_ROOT/commands.log"
echo "game says hello" >&2
exec sleep 60
"""

# The stage, as STAGE-CORE's thimsy-stage speaks the launch channel (core/protocol.rs): hello,
# spawn with the write end of the game's stderr pipe, then it answers freeze and thaw, and exits 0
# once the session reports the game's exit.
FAKE_STAGE = r"""#!/usr/bin/env python3
import array, os, socket, sys
R = os.environ["THIMSY_ROOT"]
def note(s):
    with open(R + "/commands.log", "a") as f:
        f.write(s + "\n")
note("thimsy-stage " + " ".join(sys.argv[1:]))
note("stage-env id=%s kind=%s cgroup=%s" % (os.environ.get("THIMSY_LAUNCH_ID"), os.environ.get("THIMSY_LAUNCH_KIND"),
                                            os.environ.get("THIMSY_LAUNCH_CGROUP")))
note("stage-gpu %s %s" % (os.environ.get("GALLIUM_DRIVER"), os.environ.get("LIBGL_ALWAYS_SOFTWARE")))
s = socket.socket(fileno=3)
s.send(b"hello 1")
r, w = os.pipe()
s.sendmsg([b"spawn stderr"], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array("i", [w]))])
os.close(w)
while True:
    msg, anc, flags, addr = s.recvmsg(256, socket.CMSG_SPACE(4 * 4))
    fds = []
    for level, kind, data in anc:
        if level == socket.SOL_SOCKET and kind == socket.SCM_RIGHTS:
            fds += list(array.array("i", data[: len(data) - len(data) % 4]))
    for fd in fds:
        os.close(fd)
    if not msg:
        note("stage-got eof")
        break
    text = msg.decode()
    note("stage-got " + text + (" +fd" if fds else ""))
    if text == "freeze sleep":
        s.send(b"frozen sleep")
    elif text == "thaw sleep":
        s.send(b"thawed sleep")
    elif text.startswith("exited "):
        break
os.set_blocking(r, False)
try:
    data = os.read(r, 4096).decode().strip()
except BlockingIOError:
    data = ""
note("stage-stderr " + data)
sys.exit(0)
"""


def prepare_launch(r: Root, definition: str, with_stage: bool) -> None:
    r.tool("thimsy-nano", NANO_REQUESTS)
    r.tool("fake-game", FAKE_GAME)
    r.tool("thimsy-stage", FAKE_STAGE)
    r.write("/launch.def", definition)
    r.write("/usr/share/thimsy/emulators/fakeemu.json", json.dumps({"id": "fakeemu", "kind": "standalone"}))
    if with_stage:
        r.write("/usr/share/thimsy/features/stage", "")


class LaunchCase(SessionCase):
    def cgroup(self, rel: str) -> str:
        return self.r.p("/sys/fs/cgroup/thimsy" + rel)

    def game_line(self) -> str:
        lines = self.ran("fake-game")
        return lines[0] if lines else ""

    def started_directly(self) -> int:
        """The game's pid once the session has written it and the answer: the game notes itself as soon as it
        is forked, which may be before either."""
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("1:"), what="the launch's answer")
        self.assertEqual(self.prop("sys.thimsy.session.done"), "1:ok")
        return int(self.prop("sys.thimsy.game.pid"))

    def joined_the_games_cgroup(self, game: int) -> None:
        """The game writes "0" there itself and the session its pid. The kernel takes each write for itself; this
        root's file is a plain one, which both may have open at once: the "0" then lies over the pid's first digit."""
        pid = str(game)
        self.assertIn(self.r.read("/sys/fs/cgroup/thimsy/launch-1/game/cgroup.procs"), ("0", pid, "0" + pid[1:]))


class ALaunchThroughTheStage(LaunchCase):
    """overlay.md 4.4 with a stage: Nano held, the cgroups, the stage as fd 3's peer, the game at its
    spawn, the keys, a sleep through the stage, and the end: cgroup.kill, the cgroups removed, Nano
    back."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        prepare_launch(r, "fakeemu", with_stage=True)

    def test_the_launch(self):
        wait_for(lambda: [c for c in self.ran("stage-got spawned")], what="the stage's game")
        self.assertEqual(self.prop("sys.thimsy.session.done"), "1:ok")
        self.assertEqual(self.ran("thimsy-stage"),
                         ["thimsy-stage --display kms --def fakeemu --rotation 0 --cgroup %s --launch %s --sysfs %s" %
                          (self.r.p("/sys/fs/cgroup/thimsy/launch-1/game"), self.r.p("/run/thimsy/launch.json"),
                           self.r.p("/sys"))])
        self.assertEqual(self.ran("stage-env"),
                         ["stage-env id=1 kind=standalone cgroup=/sys/fs/cgroup/thimsy/launch-1"])
        self.assertEqual(self.ran("stage-gpu"), ["stage-gpu softpipe 1"])   # the overlay's, by way of the stage
        stage = int(self.prop("sys.thimsy.stage.pid"))
        game = int(self.prop("sys.thimsy.game.pid"))
        self.assertNotEqual(stage, game)
        self.assertEqual(self.ran("stage-got spawned"), ["stage-got spawned %d +fd" % game])  # with its pidfd
        self.assertEqual(self.prop("sys.thimsy.game.definition"), "fakeemu")
        # Each joined its own cgroup before exec ("0" into cgroup.procs).
        self.assertEqual(self.r.read("/sys/fs/cgroup/thimsy/launch-1/stage/cgroup.procs"), "0")
        # The game is put there by the session too, before the stage hears of it: whichever wrote last.
        self.joined_the_games_cgroup(game)
        wait_for(self.game_line, what="the game's own note")   # the stage may hear of the game before its exec
        self.assertEqual(self.game_line(),
                         "fake-game /storage/G/a.rom SDL_VIDEODRIVER=kmsdrm OVERLAY=/run/thimsy/overlay.sock "
                         "GALLIUM=softpipe LIBGL=1 LANG=en_US.UTF-8")
        self.sync()
        self.assertEqual(self.nano_starts(), 1)   # held while the launch runs

        # A sleep: the freeze goes to the stage before the game's SIGSTOP, the thaw after the wake.
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
        wait_for(lambda: "stage-got thaw sleep" in self.commands(), what="the thaw")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")
        self.assertIn("stage-got freeze sleep", self.commands())
        log = self.log()
        self.assertLess(log.index("sleep: module Launch freeze"), log.index("sleep: signal group %d STOP" % game))
        self.assertLess(log.index("wake: module Launch thaw"), log.index("wake: signal group %d CONT" % game))
        self.assertNotIn("did not answer freeze sleep", log)
        self.assertEqual(self.r.read("/sys/fs/cgroup/thimsy/launch-1/game/cgroup.freeze").strip(), "0")

        # quit-game ends the game's group; the stage hears of it and exits; the launch is cleaned up.
        self.set_prop("sys.thimsy.session.request", "2:quit-game")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "2:ok", what="quit-game done")
        wait_for(lambda: len(self.ran("thimsy-nano")) == 2, what="Nano back after the launch")
        self.assertEqual(self.ran("stage-got exited"), ["stage-got exited %d signal 15" % game])
        self.assertEqual(self.ran("stage-stderr"), ["stage-stderr game says hello"])
        self.assertIn("Launch: cgroup.kill on launch-1", self.log())
        self.assertFalse(os.path.exists(self.cgroup("/launch-1")))
        for key in ("sys.thimsy.stage.pid", "sys.thimsy.game.pid", "sys.thimsy.game.definition",
                    "sys.gammaos.nano.app_launched"):
            self.assertIn(self.prop(key), ("", "0"), key)
        self.assertIn("thimsy-session: Launch: launch 1 ended", self.r.read("/dev/kmsg"))


# parity-07: a Nano whose launch auto-saves (Quick Resume on, a RetroArch launch: Nano's Launcher
# writes sys.thimsy.launch.autosave=1 as it starts the launch).
NANO_REQUESTS_AUTOSAVE = NANO_REQUESTS.replace(
    "\tset_prop sys.gammaos.nano.app_launched 1\n",
    "\tset_prop sys.thimsy.launch.autosave 1\n\tset_prop sys.gammaos.nano.app_launched 1\n")

# The stage for a power-off: at the session's `close save` the game quits (as RetroArch does on QUIT: its
# group ends), and the stage reports `closed graceful saved` only half a second after the game has gone
# (StageCore::finish stops the overlay and thimsy-rescue before the stage exits), then exits.
FAKE_STAGE_CLOSE = r"""#!/usr/bin/env python3
import array, os, signal, socket, sys, time
R = os.environ["THIMSY_ROOT"]
def note(s):
    with open(R + "/commands.log", "a") as f:
        f.write(s + "\n")
s = socket.socket(fileno=3)
s.send(b"hello 1")
s.send(b"spawn")
game = 0
while True:
    msg, anc, flags, addr = s.recvmsg(256, socket.CMSG_SPACE(4 * 4))
    for level, kind, data in anc:
        if level == socket.SOL_SOCKET and kind == socket.SCM_RIGHTS:
            for fd in array.array("i", data[: len(data) - len(data) % 4]):
                os.close(fd)
    if not msg:
        note("stage-got eof")
        break
    text = msg.decode()
    note("stage-got " + text)
    if text.startswith("spawned "):
        game = int(text.split()[1])
    elif text == "close save" and game > 0:
        os.killpg(game, signal.SIGTERM)
    elif text.startswith("exited "):
        break
time.sleep(0.5)
s.send(b"closed graceful saved")
note("stage-sent closed graceful saved")
sys.exit(0)
"""

# The power-off tool: what persist.props holds of Quick Resume when it runs (after the session's
# flush and sync), then a last line, so the test knows it has all of them.
POWEROFF_PERSIST = TOOL + r"""grep -h 'qr' "$THIMSY_ROOT/storage/.config/thimsy/persist.props" | sed 's/^/poweroff-persist /' >> "$THIMSY_ROOT/commands.log"
echo "poweroff-read" >> "$THIMSY_ROOT/commands.log"
"""


class APowerOffWaitsForTheStagesReport(LaunchCase):
    """parity-07: a power-off during a launch the stage runs. The game ends on the stage's close well
    before the stage reports `closed graceful saved` and exits; the shutdown waits for the launch's end, so
    the Quick Resume record is in persist.props when the power-off tool runs, and the prime stays."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        prepare_launch(r, "fakeemu", with_stage=True)
        r.tool("thimsy-nano", NANO_REQUESTS_AUTOSAVE)
        r.tool("thimsy-stage", FAKE_STAGE_CLOSE)
        r.tool("poweroff", POWEROFF_PERSIST)
        r.write("/storage/.config/thimsy/persist.props",
                "persist.gammaos.nano.qr_prepared=1\npersist.thimsy.net.proxy=proxy.lan:3128\n", 0o600)

    def test_the_record_is_written_before_the_power_off(self):
        wait_for(lambda: self.ran("stage-got spawned"), what="the stage's game")
        wait_for(self.game_line, what="the game")
        self.set_prop("sys.powerctl", "shutdown,userrequested")
        wait_for(lambda: self.ran("poweroff-read"), what="poweroff")
        cmds = self.commands()
        self.assertIn("stage-got close save", cmds)
        self.assertIn("stage-sent closed graceful saved", cmds)
        off = next(i for i, c in enumerate(cmds) if c.split(" ")[0] == "poweroff")
        self.assertLess(cmds.index("stage-sent closed graceful saved"), off)
        self.assertIn("poweroff-persist persist.thimsy.qr.closed=saved", cmds)
        self.assertIn("poweroff-persist persist.gammaos.nano.qr_prepared=1", cmds)
        self.assertIn("Launch: the stage closed the game: graceful, its state saved", self.log())
        self.assertEqual(len(self.ran("thimsy-nano")), 1)   # nothing starts again in a shutdown


# A stage that has not asked for its game yet: at `close` it takes half a second, then exits.
FAKE_STAGE_NO_GAME = r"""#!/usr/bin/env python3
import os, socket, sys, time
R = os.environ["THIMSY_ROOT"]
def note(s):
    with open(R + "/commands.log", "a") as f:
        f.write(s + "\n")
s = socket.socket(fileno=3)
s.send(b"hello 1")
note("stage-ready")
while True:
    text = s.recv(256).decode()
    note("stage-got " + (text or "eof"))
    if text in ("", "close"):
        break
time.sleep(0.5)
note("stage-exits")
sys.exit(0)
"""


class APowerOffWithNoGameInFront(LaunchCase):
    """A power-off while no game has a pid: the launch's stage is asked to close and waited for all the same.
    The same path closes the apps parked behind the home, which need a display lease and so are played by
    launch_test (KeepRunningTest)."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        prepare_launch(r, "fakeemu", with_stage=True)
        r.tool("thimsy-stage", FAKE_STAGE_NO_GAME)

    def test_the_stage_is_closed_before_the_power_off(self):
        wait_for(lambda: self.ran("stage-ready"), what="the stage")
        self.assertEqual(self.prop("sys.thimsy.game.pid"), "")
        self.set_prop("sys.powerctl", "shutdown,userrequested")
        wait_for(lambda: self.ran("poweroff"), what="poweroff")
        cmds = self.commands()
        off = next(i for i, c in enumerate(cmds) if c.split(" ")[0] == "poweroff")
        self.assertIn("stage-got close", cmds)
        self.assertIn("stage-exits", cmds[:off])
        self.assertEqual(self.nano_starts(), 1)   # nothing starts again in a shutdown


class ALaunchWithNoStage(LaunchCase):
    """The direct path, for images without thimsy-stage: the session forks the game itself into the
    launch's game cgroup, with no overlay socket, and ends the launch when the game ends."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        prepare_launch(r, "fakeemu", with_stage=False)

    def test_the_launch(self):
        wait_for(self.game_line, what="the game")
        game = self.started_directly()
        self.assertIn("OVERLAY=unset", self.game_line())
        self.assertIn("SDL_VIDEODRIVER=kmsdrm", self.game_line())
        self.assertEqual(self.ran("thimsy-stage"), [])
        self.assertEqual(self.prop("sys.thimsy.stage.pid"), "")
        self.joined_the_games_cgroup(game)
        self.sync()
        self.assertEqual(self.nano_starts(), 1)
        os.killpg(game, signal.SIGTERM)
        wait_for(lambda: len(self.ran("thimsy-nano")) == 2, what="Nano back after the game")
        self.assertFalse(os.path.exists(self.cgroup("/launch-1")))
        self.assertEqual(self.prop("sys.thimsy.game.pid"), "")
        self.assertIn("Launch: launch 1 ends: the game ended", self.log())


# A Nano that asks for its launch while the session is busy mounting a drive: its first run waits for the
# mount to begin, then goes on as above.
NANO_REQUESTS_IN_A_MOUNT = NANO_REQUESTS.replace(
    'if [ "$n" = 1 ]; then\n',
    'if [ "$n" = 1 ]; then\n'
    '\techo $$ > "$R/nano.first"\n'
    '\ti=0; while [ ! -e "$R/mount.began" ] && [ $i -lt 600 ]; do i=$((i + 1)); sleep 0.05; done\n')

# The mount, which the session waits for: it ends once that Nano has exited (a zombie, until the session
# collects it).
MOUNT_UNTIL_NANO_EXITS = TOOL + r"""R=$THIMSY_ROOT
: > "$R/mount.began"
p=$(cat "$R/nano.first")
i=0
while [ -e "/proc/$p" ] && [ "$(cut -d' ' -f3 "/proc/$p/stat")" != Z ] && [ $i -lt 160 ]; do i=$((i + 1)); sleep 0.05; done
echo "mount-saw-nano $(cut -d' ' -f3 "/proc/$p/stat")" >> "$R/commands.log"
"""


class ALaunchAskedForDuringAMount(LaunchCase):
    """A drive's check ends and the session mounts it; meanwhile Nano asks for a launch and exits. The session
    collects Nano's exit in the pass the check's end began, before its loop has heard of the request: the
    launch goes on all the same, and Nano is not started in its place."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        prepare_launch(r, "fakeemu", with_stage=False)
        r.tool("thimsy-nano", NANO_REQUESTS_IN_A_MOUNT)
        r.tool("mount", MOUNT_UNTIL_NANO_EXITS)
        r.write("/dev/mmcblk1", gpt_image(CARD1_TABLE + [(5, BASIC_DATA, "games")]))
        r.write("/dev/mmcblk1p5", exfat_image(0x9602C755, "THIMSY", dirty=True))
        r.partition(SLOT1, "mmcblk1", 5, "games")

    def test_the_launch(self):
        wait_for(lambda: self.r.read("/nano.first").strip(), what="Nano")
        self.uevent("add", "mmcblk1p5", "partition", "PARTN=5\nPARTNAME=games\n")   # checked, then mounted
        wait_for(lambda: self.ran("mount-saw-nano"), what="the mount")
        self.assertEqual(self.ran("mount-saw-nano"), ["mount-saw-nano Z"])
        wait_for(lambda: self.game_line() or self.nano_starts() > 1, what="the game")
        game = self.started_directly() if self.nano_starts() == 1 else 0
        self.sync()
        self.assertEqual(self.nano_starts(), 1, self.log())
        self.assertEqual(len(self.ran("fake-game")), 1)
        os.killpg(game, signal.SIGTERM)
        wait_for(lambda: len(self.ran("thimsy-nano")) == 2, what="Nano back after the game")


# A Nano that crashes on its way out (CU-NANO-HEAP-2). launch.nanos has what each run does, a word a run:
# note (queues a launch and dies of SIGSEGV before it has asked for it), asked (the same, just after it
# asked), refused (the same with a launch the session refuses), clean (queues it and exits 0 without asking),
# old (dies with a note another Nano made), again (what main_linux.cpp does with THIMSY_LAUNCH_AGAIN: takes
# the note, asks, exits 0), dies (takes the note and dies), waits (queues it and goes no further), hangs (asks
# and never exits). Any other run is the home, and stays. Each run notes its word, or "home", and the variable.
# The note has a file name that is no UTF-8, as an ext4 drive or a share may.
NANO_CRASHES = TOOL + r"""R=$THIMSY_ROOT
""" + NANO_SETS + r"""n=$(cat "$R/nano.runs" 2>/dev/null || echo 0)
n=$((n + 1))
echo "$n" > "$R/nano.runs"
what=$(cut -d' ' -f"$n" "$R/launch.nanos")
echo "nano-run ${what:-home} again=${THIMSY_LAUNCH_AGAIN-unset} launched=$(cat "$R/run/thimsy/props/sys.gammaos.nano.app_launched" 2>/dev/null)" >> "$R/commands.log"
note=$R/run/thimsy/launch-pending.json
note() {
	printf '{"version": 1, "pid": %s, "queued_ms": %s, "rom": "/storage/G/Pok\351mon.gba"}\n' "$1" "$(cut -d' ' -f1 /proc/uptime | tr -d . | sed 's/$/0/')" > "$note.tmp"
	mv "$note.tmp" "$note"
	set_prop sys.gammaos.nano.app_launched 1
}
ask() {
	printf '{"version": 1, "definition": "%s", "argv": ["%s/fake-game", "/storage/G/a.rom"]}\n' \
		"$1" "$THIMSY_TOOLDIR" > "$R/run/thimsy/launch.json"
	set_prop sys.thimsy.session.request "$n:launch"
}
case "$what" in
note) note $$; kill -SEGV $$ ;;
asked) note $$; ask fakeemu; kill -SEGV $$ ;;
refused) note $$; ask nosuch; kill -SEGV $$ ;;
clean) note $$; exit 0 ;;
old) note 1; kill -SEGV $$ ;;
again) rm "$note" || exit 1; ask fakeemu; exit 0 ;;
dies) rm "$note"; kill -SEGV $$ ;;
waits) note $$ ;;
hangs) note $$; ask fakeemu; rm "$note" ;;
esac
exec sleep 1000
"""


class ANanoThatCrashesOnItsWayOut(LaunchCase):
    nanos = "note again"
    TOAST = "/storage/.config/thimsy/data/system/nano_prompt/toast.json"

    @classmethod
    def prepare(cls, r: Root) -> None:
        prepare_launch(r, "fakeemu", with_stage=False)
        r.tool("thimsy-nano", NANO_CRASHES)
        r.write("/launch.nanos", cls.nanos + " ")   # cut gives a line with no blank whole

    def runs(self, n: int):
        wait_for(lambda: len(self.ran("nano-run")) >= n, what="Nano's run %d" % n)
        return [ln.split()[1:] for ln in self.ran("nano-run")]

    def noted(self) -> bool:
        return os.path.exists(self.r.p("/run/thimsy/launch-pending.json"))

    def game(self, timeout: float = 30.0) -> int:
        wait_for(lambda: self.game_line(), timeout, what="the game")
        wait_for(lambda: self.prop("sys.thimsy.game.pid"), what="the game's pid")
        return int(self.prop("sys.thimsy.game.pid"))


class TheNextNanoHandsItOver(ANanoThatCrashesOnItsWayOut):
    def test_the_launch(self):
        game = self.game()
        runs = self.runs(2)
        self.assertEqual(runs[0][:2], ["note", "again=unset"])
        self.assertEqual(runs[1][0], "again")
        self.assertRegex(runs[1][1], r"^again=[0-9]+$")
        self.assertEqual(runs[1][2], "launched=1")   # the keys are as after a clean exit
        self.assertIn("nano exited (signal 11)", self.log())   # and the crash is a crash
        self.assertFalse(self.noted())
        os.killpg(game, signal.SIGTERM)
        self.assertEqual(self.runs(3)[2], ["home", "again=unset", "launched=0"])
        self.assertEqual(len(self.ran("fake-game")), 1)


class ACrashAfterTheRequest(ANanoThatCrashesOnItsWayOut):
    nanos = "asked"

    def test_started_once(self):
        game = self.game()
        self.assertEqual(len(self.runs(1)), 1)
        self.assertFalse(self.noted())
        os.killpg(game, signal.SIGTERM)
        self.assertEqual(self.runs(2)[1][:2], ["home", "again=unset"])
        self.assertEqual(len(self.ran("fake-game")), 1)


class ACrashAfterARefusal(ANanoThatCrashesOnItsWayOut):
    """The session has read the request and refused it: the next Nano does not ask again."""
    nanos = "refused"

    def test_the_home(self):
        self.assertEqual(self.runs(2)[1], ["home", "again=unset", "launched=0"])
        self.assertFalse(self.noted())
        self.assertEqual(self.prop("sys.thimsy.session.done"), "1:error:no definition nosuch")
        self.assertIn('"key":"launch_failed"', self.r.read(self.TOAST))


class ANanoThatHangsAfterTheRequest(ANanoThatCrashesOnItsWayOut):
    """Its menu waits for a share that has stopped answering: killed after 20 s, and the game starts."""
    nanos = "hangs"

    def test_started_once(self):
        game = self.game(60)
        self.assertEqual(len(self.runs(1)), 1)
        self.assertIn("nano exited (signal 9)", self.log())
        self.assertNotIn("launch_failed", self.r.read(self.TOAST))
        os.killpg(game, signal.SIGTERM)
        self.assertEqual(self.runs(2)[1][:2], ["home", "again=unset"])
        self.assertEqual(len(self.ran("fake-game")), 1)


class ARestartAskedForWithALaunchQueued(ANanoThatCrashesOnItsWayOut):
    nanos = "waits"

    def test_the_home(self):
        # The key is written after the note: a restart between the two would find it never set.
        wait_for(lambda: self.noted() and self.prop("sys.gammaos.nano.app_launched") == "1", what="the note and its key")
        self.set_prop("sys.thimsy.session.request", "7:restart-nano")
        self.assertEqual(self.runs(2)[1], ["home", "again=unset", "launched=0"])
        self.assertIn("nano exited (signal 15)", self.log())
        self.assertFalse(self.noted())
        self.assertEqual(self.ran("fake-game"), [])


class TheSessionsOwnRestartWithALaunchQueued(ANanoThatCrashesOnItsWayOut):
    """An eMMC that appears late has Nano started again (check_nano_jail); nobody asked for the home."""
    nanos = "waits again"

    @classmethod
    def prepare(cls, r: Root) -> None:
        super().prepare(r)
        for n in ("mmcblk0", "mmcblk0boot0", "mmcblk0p1"):
            os.remove(r.p("/dev/" + n))

    def test_the_launch(self):
        wait_for(self.noted, what="the note")
        self.r.write("/dev/mmcblk0", "")
        self.uevent("add", "mmcblk0", "disk")
        self.game()
        self.assertIn("eMMC nodes appeared after Nano started", self.log())
        self.assertEqual(self.runs(2)[1][0], "again")
        self.assertEqual(len(self.ran("fake-game")), 1)


class ANanoThatCrashesAtEveryLaunch(ANanoThatCrashesOnItsWayOut):
    nanos = "note dies"

    def test_the_third_is_the_home(self):
        self.assertEqual(self.runs(3)[2], ["home", "again=unset", "launched=0"])
        self.assertEqual(self.ran("fake-game"), [])


class ANoteThatIsNotTheDeadNanos(ANanoThatCrashesOnItsWayOut):
    nanos = "old"

    def test_the_home(self):
        self.assertEqual(self.runs(2)[1], ["home", "again=unset", "launched=0"])
        self.assertFalse(self.noted())
        self.assertEqual(self.ran("fake-game"), [])


class ANoteOfANanoThatDidNotCrash(ANanoThatCrashesOnItsWayOut):
    nanos = "clean"

    def test_the_home(self):
        self.assertEqual(self.runs(2)[1], ["home", "again=unset", "launched=0"])
        self.assertFalse(self.noted())
        self.assertEqual(self.ran("fake-game"), [])


class ALaunchThatIsRefused(LaunchCase):
    """A definition that does not exist: the request is answered with the error, Nano is never held,
    and its exit 0 brings it back at once."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        prepare_launch(r, "nosuch", with_stage=True)

    def test_refused(self):
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("1:"), what="the answer")
        self.assertEqual(self.prop("sys.thimsy.session.done"), "1:error:no definition nosuch")
        wait_for(lambda: len(self.ran("thimsy-nano")) == 2, what="Nano back")
        self.assertEqual(self.ran("thimsy-stage"), [])
        self.assertEqual(self.ran("fake-game"), [])
        self.assertFalse(os.path.exists(self.cgroup("/launch-1")))



class ProgramsOnTheGamesDrive(SessionCase):
    """linux/docs/programs.md 4: what Nano reads of the programs on the games drive, the folders made there, a
    launch whose program is not there answered while Nano is up, and programs:look and :remove. Fake hardware
    mounts nothing, so that part is linux/tests/qemu/programs_guest.py's."""

    DRIVE = "/storage/AAAA-0001"
    LOOK = "/run/thimsy/programs.json"

    @classmethod
    def file(cls, ident: str) -> str:
        return "%s/Linux/opt/%s/%s-%s.img" % (cls.DRIVE, ident, ident, "1" * 12)

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.partition(SLOT1, "mmcblk1", 6, "games")
        r.write("/dev/mmcblk1", gpt_image(CARD1_TABLE + [(6, BASIC_DATA, "games")]))
        r.write("/dev/mmcblk1p6", exfat_image(0xAAAA0001, "THIMSY"))
        r.write("/usr/share/thimsy/linux-folder/README.txt", "what this folder is\n")
        r.write("/usr/share/thimsy/emulators/fakeemu.json", json.dumps({"id": "fakeemu", "kind": "standalone"}))
        r.write("/usr/share/thimsy/programs.json", json.dumps({"format": 1, "programs": [
            {"id": i, "kind": "program", "group": i, "name": i, "version": "1", "folder": i,
             "file": i + "-" + "1" * 12 + ".img", "size": 12288, "sha256": "2" * 64, "data_blocks": 2,
             "root": "a" * 64, "provides": ["/usr/bin/" + i], "with": []} for i in ("one", "two")]}))
        r.write(cls.file("one"), b"\0" * 12288)

    def ask(self, text: str) -> str:
        self.set_prop("sys.thimsy.session.request", text)
        n = text.split(":")[0]
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith(n + ":"), what="the answer to " + text)
        return self.prop("sys.thimsy.session.done")

    def look(self) -> dict:
        return json.loads(self.r.read(self.LOOK, "{}"))

    def test_the_programs(self):
        self.set_prop("sys.thimsy.nano.first_frame", "1")
        self.uevent("add", "mmcblk1p6", "partition")
        wait_for(lambda: self.volume("AAAA-0001"), what="the games drive")
        # A launch that runs already gets the drive too (fake hardware says what it would cover).
        wait_for(lambda: "covers on " + self.DRIVE in self.log(), what="the covers of a new drive")
        self.assertFalse(os.path.exists(self.r.p(self.LOOK)))   # nothing before the menu
        self.set_prop("sys.thimsy.nano.menu_shown", "1")
        wait_for(lambda: self.look().get("state") == "ready", what="the look")
        self.assertEqual(self.look()["programs"], {"one": "ok", "two": "missing"})
        self.assertEqual(self.look()["drive"], self.DRIVE)
        # Made after the look is written, the README last.
        wait_for(lambda: self.r.read(self.DRIVE + "/Linux/README.txt") == "what this folder is\n", what="the folders")
        self.assertTrue(os.path.isdir(self.r.p(self.DRIVE + "/Linux/home")))

        self.r.write("/run/thimsy/launch.json", json.dumps({
            "version": 1, "definition": "fakeemu", "argv": ["/usr/bin/two", "/storage/G/a.rom"], "env": {},
            "rom": "/storage/G/a.rom"}))
        self.assertEqual(self.ask("1:launch"), "1:error:program:missing:two")
        self.assertEqual(self.nano_exits(), 0)
        self.assertEqual(self.prop("sys.thimsy.game.pid"), "")

        self.r.write(self.file("two"), b"\0" * 12288)   # copied back
        before = int(self.prop("sys.thimsy.programs.rev"))
        self.assertEqual(self.ask("2:programs:look"), "2:ok")
        self.assertEqual(self.look()["programs"], {"one": "ok", "two": "ok"})
        self.assertEqual(int(self.prop("sys.thimsy.programs.rev")), before + 1)
        self.assertEqual(self.ask("3:programs:remove:one"), "3:ok")
        self.assertFalse(os.path.exists(self.r.p(self.file("one"))))
        self.assertTrue(os.path.exists(self.r.p(self.file("two"))))
        self.assertEqual(self.look()["programs"], {"one": "missing", "two": "ok"})
        self.assertEqual(self.ask("4:eject:AAAA-0001"), "4:ok")
        wait_for(lambda: self.look()["state"] == "nodrive", what="no drive")


if __name__ == "__main__":
    unittest.main(verbosity=2)
