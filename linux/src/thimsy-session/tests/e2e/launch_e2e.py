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

Run by `make e2e` after test_e2e.py (THIMSY_SESSION_BIN names the binary). Python 3.8+, standard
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

# The stage, as STAGE-CORE's thimsy-stage speaks the launch channel (src/core/Protocol.h): hello,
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
        self.assertIn(self.r.read("/sys/fs/cgroup/thimsy/launch-1/game/cgroup.procs"), ("0", str(game)))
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
        self.assertIn(self.r.read("/sys/fs/cgroup/thimsy/launch-1/game/cgroup.procs"), ("0", str(game)))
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


if __name__ == "__main__":
    unittest.main(verbosity=2)
