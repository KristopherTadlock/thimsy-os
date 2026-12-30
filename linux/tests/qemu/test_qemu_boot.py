# SPDX-License-Identifier: MIT
"""The QEMU boot test (IMPLEMENTATION E.9; decisions I8, CU-FIRST-BOOT-7).

Boots a built qemu-aarch64-virt card's first start with
board/qemu-aarch64-virt/run-qemu.sh, and follows it as a person would, on the
serial console and the screen. The checks run in order on the one boot:
   1. "thimsy: rcS done" and "thimsy-session: nano started" on the console;
   2. root logs in on the serial getty (dev images; SSH is on there, so its
      default password is asked). From then on Nano's own log
      (/run/thimsy/log/nano/nano.log) is followed through the console;
   3. Nano starts the setup wizard and puts its first picture on the display;
   4. the screen (QMP screendump) is a picture, not one flat colour;
   5. Enter through QMP, which thimsy-padd maps to BTN_SOUTH through
      qemu-virt.json's pad section, moves the wizard on past its languages;
   6. nothing in Nano's log says that EGL or the framebuffers failed;
   7. the games drive of a new card is made and mounted at this first start;
   8. eth0 is up with an address;
   9. with the wizard marked as done, as it marks itself, Nano starts again at
      its home and draws it;
  10. root_orders_probe.sh as a standalone emulator and as an app
      (ROOT-ORDERS): what a launch must not reach is refused, what it needs
      works;
  11. thimsy-padd, killed, comes back and has its sources again, which the
      first one took out of /dev/input (CU-FIRST-BOOT-14);
  12. the power goes off through thimsy-prop (sys.powerctl): QEMU exits 0.
A check that fails does not stop those after it. The boot clock's timeline
(/run/thimsy/boot/*, uptime seconds) is printed at the end.

It runs only when THIMSY_QEMU=1, with the card and kernel of a built
thimsy_qemu_aarch64_hw (THIMSY_QEMU_IMAGES, default images/thimsy_qemu_aarch64_hw
in build.sh's work folder: THIMSY_WORK, or <repo>/work/linux), qemu-system-aarch64
on PATH and Unix sockets (not Windows). Without THIMSY_QEMU=1 it is skipped; with it,
anything missing is a failure, as nothing would be booted.
THIMSY_QEMU_ARTIFACTS is the folder that keeps the serial log (serial.log),
Nano's log, the other logs and the pictures (*.png); without it they go to a
new folder in the temporary directory, whose name is printed.

Software drawing in an emulated processor takes about half a second a frame at
640x480, the size used here (3 s at the card's own 1280x800), and a page change
of the wizard takes 30 frames: the time limits are for that.
THIMSY_QEMU_TIMEOUT (1500) is the one for each step of the boot, in seconds.

The checks of this file that need no QEMU (what is read from the console and
the screen, the probe, run-qemu.sh) always run; some need a POSIX shell.

    THIMSY_QEMU=1 python3 -m unittest discover -s tests -t . -p test_qemu_boot.py
"""
from __future__ import annotations

import base64
import collections
import io
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zlib
from pathlib import Path
from typing import IO, Callable, Dict, List, Optional, Tuple

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent.parent
REPO = LINUX.parent
sys.path.insert(0, str(LINUX / "tools"))

import check_rcs  # noqa: E402

SHELLS = check_rcs.find_shells()
SH: Optional[List[str]] = SHELLS[0] if SHELLS else None
PROBE = HERE / "root_orders_probe.sh"
RUN_QEMU = LINUX / "board/qemu-aarch64-virt/run-qemu.sh"
IMAGES = Path(os.environ.get("THIMSY_QEMU_IMAGES") or Path(
    os.environ.get("THIMSY_WORK") or REPO / "work/linux") / "images/thimsy_qemu_aarch64_hw")   # as build.sh
TIMEOUT = float(os.environ.get("THIMSY_QEMU_TIMEOUT", "1500"))
# One command's: the first start copies and checks the programs (800 MB) for some 12 minutes here, and a
# command can wait a minute and more for a processor meanwhile.
COMMAND_TIMEOUT = 300.0
SCREEN = (640, 480)
# On the serial console (/dev/kmsg): rcS's last line, and the session's each time it starts Nano.
RCS_DONE = "thimsy: rcS done"
NANO_STARTED = "thimsy-session: nano started"
NANO_EXITED = "thimsy-session: nano exited"
# In Nano's log (nano/NanoMenuSetupWizard.cpp, NanoMenuDrm.cpp, NanoMenuStrings.cpp).
NANO_LOG = "/run/thimsy/log/nano/nano.log"
WIZARD_STARTED = "NanoMenu: setup wizard started"
FIRST_FLIP = "NanoMenu AHB flip #0 "
LANGUAGE_CHOSEN = "NanoMenu: applied system locale "
GAMES_READ = "NanoMenu: background scan thread complete"
# The home takes a system's theme once there is one with games.
SYSTEM_SHOWN = "esde: adopted system theme (sys='"
# Settings > Display > Screen Timeout; its "Never" is INT_MAX.
SCREEN_TIMEOUT = "persist.thimsy.system.screen_off_timeout"
E9_APPEND = "root=/dev/vda3 rootfstype=erofs ro gpt init=/init console=ttyAMA0 vt.global_cursor_default=0"


# --- what is read from the console and the screen ------------------------------------

# The games and pictures of the pack-in index that are not on the drive (%s), then how many it names.
INDEXED_FILES = ("grep -o '@GAMES@/[^\"]*' /usr/share/thimsy/pack-ins/nano-index.json | sort -u | { n=0; "
                 "while IFS= read -r f; do n=$((n + 1)); [ -s \"%s/${f#@GAMES@/}\" ] || echo \"$f\"; done; echo $n; }")


def shell_line(command: str, tag: str) -> str:
    """COMMAND as it is typed at the console: each line it prints comes back as "TAG: line", then
    "TAG: rc=N". The console echoes what is typed, so the line itself never has "TAG: " in it."""
    line = "{ %s; printf '\\nrc=%%s\\n' $?; } 2>&1 | sed 's/^/%s''%s: /'" % (command, tag[:1], tag[1:])
    assert "\n" not in line and len(line) < 1000, line   # ash's line editing takes 1023 (busybox)
    return line


def shell_output(lines: List[str], tag: str) -> Optional[Tuple[int, List[str]]]:
    """(exit status, output) of shell_line(..., TAG) from the console's lines; None while it runs.
    Other programs write to the console too, and a prompt may stand before a line."""
    out: List[str] = []
    for line in lines:
        m = re.search(r"(?:^|[^\w])%s: (.*)$" % re.escape(tag), line)
        if not m:
            continue
        end = re.match(r"rc=(\d+)$", m.group(1))
        if end:
            if out and not out[-1]:
                out.pop()   # shell_line's own line end
            return int(end.group(1)), out
        out.append(m.group(1))
    return None


def egl_faults(lines: List[str]) -> List[str]:
    """The lines of Nano's log that say the display could not be set up: Mesa's ("virtio_gpu: driver
    missing", "DRI2: failed to create screen"), Nano's EGL setup, and a buffer the card did not take.
    GBM looks for virtio-gpu's own driver too, which the software pack does not have, and then takes
    the software one: that line is none when Nano's GBM device comes after it.
    A refused AB24 is none: DrmBuffersGbm.cpp asks virtio-gpu for it once, then goes on to XR24
    (CU-FIRST-BOOT-2)."""
    bad = re.compile(r"driver missing|failed to create (?:\w+ )?screen|\begl\w*\b.*\bfail"
                     r"|\bADDFB2 (?!of AB24 ).*\bfail|\bgbm_\w+\((?!.* AB24 ).*\bfail"
                     r"|DRM zero-copy \(.*(?:missing|no DRM fd|dma-buf image failed)", re.I)
    faults: List[str] = []
    for line in lines:
        if "ThimsyDrmGbm: gbm device on DRM fd" in line and faults and "driver missing" in faults[-1]:
            faults.pop()
        elif bad.search(line):
            faults.append(line)
    return faults


def mounts_of(mounts: List[str], dev: str) -> List[Tuple[str, str]]:
    """(folder, filesystem) of each mount of DEV in /proc/mounts' lines."""
    fields = [line.split() for line in mounts]
    return [(f[1], f[2]) for f in fields if len(f) >= 4 and f[0] == dev]


def inet_addresses(lines: List[str]) -> List[str]:
    """The IPv4 addresses in "ip -4 -o addr" lines, without their prefix lengths."""
    return [m.group(1) for m in (re.search(r"\binet (\d+(?:\.\d+){3})/\d+", line) for line in lines) if m]


class Picture:
    """A binary PPM (P6), as QMP's screendump writes it."""

    def __init__(self, data: bytes) -> None:
        m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255\s", data)
        if not m:
            raise ValueError("not a P6 picture: %r" % data[:16])
        self.width, self.height = int(m.group(1)), int(m.group(2))
        self.rgb = data[m.end():]
        if len(self.rgb) != self.width * self.height * 3:
            raise ValueError("a %dx%d picture of %d bytes" % (self.width, self.height, len(self.rgb)))

    def drawn(self) -> float:
        """The part of the pixels that is not of the most common colour, 0 to 1."""
        colours = collections.Counter(self.rgb[i:i + 3] for i in range(0, len(self.rgb), 3))
        return 1.0 - colours.most_common(1)[0][1] / float(self.width * self.height)

    def differs(self, other: "Picture") -> float:
        """The part of the pixels that is not as in OTHER, 0 to 1."""
        if (self.width, self.height) != (other.width, other.height):
            return 1.0
        same = sum(self.rgb[i:i + 3] == other.rgb[i:i + 3] for i in range(0, len(self.rgb), 3))
        return 1.0 - same / float(self.width * self.height)

    def flat(self) -> bool:
        """One colour, or as good as: Nano drew 16x16 pixels of an 1280x800 screen once."""
        return self.drawn() < 0.01

    def png(self) -> bytes:
        def chunk(kind: bytes, body: bytes) -> bytes:
            return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
        row = self.width * 3
        rows = b"".join(b"\0" + self.rgb[y * row:(y + 1) * row] for y in range(self.height))
        return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", self.width, self.height, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def probe_expectations() -> Dict[str, str]:
    """{check: what a launch must report}, from root_orders_probe.sh's own lines."""
    want: Dict[str, str] = {}
    for m in re.finditer(r"(?m)^(must|must_not) (\S+) ", PROBE.read_text(encoding="utf-8")):
        assert m.group(2) not in want, m.group(2)
        want[m.group(2)] = "works" if m.group(1) == "must" else "refused"
    return want


def probe_results(lines: List[str]) -> Dict[str, str]:
    """{check: what the launch reported} from the console's lines."""
    found = (re.search(r"\bprobe-line (works|BROKEN|refused|REACHED) (\S+)$", line) for line in lines)
    return {m.group(2): m.group(1) for m in found if m}


# The probe has ended. The console echoes what is typed at it (ash's line editing does, whatever stty
# says), so this is never typed as it is printed: probe_commands spells it with quotes in it.
PROBE_OVER = "probe-over"
# What thimsy-session writes to its log once it holds a launch for Nano (modules/Launch.cpp).
HOLD_LINE = "asked for; waiting for Nano to exit"


def probe_commands(kind: str) -> List[str]:
    """What is typed at the console to run root_orders_probe.sh as a launch of this kind, line by
    line: a console takes only so much at once. Nano is told to exit as soon as the session holds
    the launch, as Nano does by itself after its own request."""
    script, out = "/storage/ports/probe.sh", "/storage/ports/probe.%s.out" % kind
    name = "probe-" + kind
    spec = {"definition": name, "argv": ["/bin/sh", script, out], "hook": "none", "cwd": "/storage/ports"}
    lines = ["rm -f %s %s; mkdir -p /storage/.config/thimsy/emulators" % (script, out)]
    lines += ["echo %s >>/run/probe.b64" % part
              for part in base64.encodebytes(PROBE.read_bytes()).decode("ascii").split()]
    lines += [
        "base64 -d /run/probe.b64 >%s; rm -f /run/probe.b64" % script,
        "echo '%s' >/storage/.config/thimsy/emulators/%s.json" % (json.dumps({"kind": kind}), name),
        "echo '%s' >/run/thimsy/launch.json" % json.dumps(spec),
        "thimsy-prop set sys.thimsy.session.request 9%d:launch" % len(kind),
        "for i in $(seq 40); do grep -q 'launch of %s .*%s' /run/thimsy/log/session.log && break; sleep 0.1; done; "
        "kill $(cat /run/thimsy/nano.pid)" % (name, HOLD_LINE),
        "for i in $(seq 120); do grep -qx end %s 2>/dev/null && break; sleep 1; done; "
        "sed 's/^/probe-line /' %s; echo %s\"%s\"" % (out, out, PROBE_OVER[:6], PROBE_OVER[6:]),
    ]
    return lines


def _missing() -> Optional[str]:
    """What the boot needs and this host does not have."""
    if SH is None:
        return "no POSIX shell"
    if not hasattr(socket, "AF_UNIX") or os.name == "nt":
        return "QMP over a Unix socket needs Linux"
    if shutil.which(os.environ.get("QEMU", "qemu-system-aarch64")) is None:
        return "qemu-system-aarch64 is not on PATH"
    for f in ("Image", "thimsy-qemu-virt.img"):
        if not (IMAGES / f).is_file():
            return "no built card: %s is missing" % (IMAGES / f)
    return None


class Console:
    """The serial console: STREAM read on a thread, line by line, and kept in LOG. Nothing is used
    up by reading it, so each wait says from which line on it looks (mark())."""

    ASKS = (b"login: ", b"assword: ")   # they end no line, and nor does a shell's prompt:
    SHELLS = (b"# ", b"~ # ")             # /etc/profile's, and BusyBox's own

    def __init__(self, stream: IO[bytes], stdin: IO[bytes], log: Optional[Path] = None) -> None:
        self.stream, self.stdin = stream, stdin
        self.lines: List[str] = []
        self.more = threading.Condition()
        self.log = open(str(log), "wb") if log else None
        self.t0 = time.monotonic()
        self.thread = threading.Thread(target=self._pump, daemon=True)
        self.thread.start()

    def _pump(self) -> None:
        buf = b""
        while True:
            ch = self.stream.read(1)
            if ch:
                buf += ch
            if ch == b"\n" or buf.endswith(self.ASKS) or buf in self.SHELLS or (not ch and buf):
                line = buf.decode("utf-8", "replace").rstrip("\r\n")
                if self.log:
                    self.log.write(("[%7.2f] %s\n" % (time.monotonic() - self.t0, line)).encode("utf-8"))
                    self.log.flush()
                with self.more:
                    self.lines.append(line)
                    self.more.notify_all()
                buf = b""
            if not ch:
                break
        if self.log:
            self.log.close()

    def mark(self) -> int:
        with self.more:
            return len(self.lines)

    def since(self, mark: int) -> List[str]:
        with self.more:
            return self.lines[mark:]

    def wait(self, needle: str, timeout: float, mark: int = 0) -> str:
        """The first line from MARK on with NEEDLE in it."""
        return self.wait_line(lambda line: needle in line, repr(needle), timeout, mark)

    def wait_line(self, good: Callable[[str], bool], what: str, timeout: float, mark: int = 0) -> str:
        at, end = mark, time.monotonic() + timeout
        while True:
            with self.more:
                if at >= len(self.lines):
                    self.more.wait(1)
                new, at = self.lines[at:], max(at, len(self.lines))
            for line in new:
                if good(line):
                    return line
            if not new and not self.thread.is_alive():
                raise AssertionError("QEMU ended before %s" % what)
            if time.monotonic() > end:
                raise AssertionError("no %s within %.0f s" % (what, timeout))

    def send(self, text: str) -> None:
        self.stdin.write(text.encode())
        self.stdin.flush()


class RootShell:
    """root's shell on the console."""

    LOG = "nanolog"   # before each line of Nano's log on the console

    def __init__(self, console: Console) -> None:
        self.console = console
        self.count = 0

    def login(self, password: str) -> None:
        # The getty may have asked before anyone listened, or be waiting behind the boot's messages.
        mark = self.console.mark()
        self.console.send("\n")
        self.console.wait("login: ", 120, mark)
        mark = self.console.mark()
        self.console.send("root\n")
        # Before SSH has started (a deferred service) root has no password.
        prompts = [p.decode() for p in Console.SHELLS]
        if self.console.wait_line(lambda line: "assword: " in line or line in prompts, "answer to the login",
                                  60, mark) not in prompts:
            self.console.send(password + "\n")
        rc, out = self.run("id -u", 60)
        if (rc, out) != (0, ["0"]):
            raise AssertionError("no root shell on the console: %r" % (out,))
        # The kernel's messages would land in the middle of the lines read here.
        self.run("dmesg -n 1")

    def run(self, command: str, timeout: float = COMMAND_TIMEOUT) -> Tuple[int, List[str]]:
        self.count += 1
        tag = "sh%d" % self.count
        mark, end = self.console.mark(), time.monotonic() + timeout
        self.console.send(shell_line(command, tag) + "\n")
        while True:
            done = shell_output(self.console.since(mark), tag)
            if done:
                return done
            if not self.console.thread.is_alive() or time.monotonic() > end:
                raise AssertionError("no end of %r within %.0f s" % (command, timeout))
            time.sleep(0.2)

    def poll(self, command: str, good: Callable[[int, List[str]], bool], timeout: float) -> Tuple[int, List[str]]:
        """COMMAND again and again until GOOD(status, output), or the last answer when time is up."""
        end = time.monotonic() + timeout
        while True:
            rc, out = self.run(command)
            if good(rc, out) or time.monotonic() > end:
                return rc, out
            time.sleep(3)

    def follow_nano_log(self) -> None:
        self.console.send("tail -n +1 -F %s 2>/dev/null | sed 's/^/%s''%s: /' &\n" % (
            NANO_LOG, self.LOG[:4], self.LOG[4:]))

    def nano_log(self, mark: int = 0) -> List[str]:
        found = (re.search(r"%s: (.*)$" % self.LOG, line) for line in self.console.since(mark))
        return [m.group(1) for m in found if m]


class Qmp:
    def __init__(self, path: str, timeout: float = 30) -> None:
        end = time.monotonic() + timeout
        while True:
            try:
                self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)  # type: ignore[attr-defined]
                self.sock.connect(path)
                break
            except OSError:
                if time.monotonic() > end:
                    raise
                time.sleep(0.2)
        self.f = self.sock.makefile("rwb")
        json.loads(self.f.readline())          # the greeting
        self.cmd("qmp_capabilities")

    def cmd(self, name: str, **args: object) -> dict:
        msg = {"execute": name}
        if args:
            msg["arguments"] = args  # type: ignore[assignment]
        self.f.write((json.dumps(msg) + "\n").encode())
        self.f.flush()
        while True:
            reply = json.loads(self.f.readline())
            if "return" in reply or "error" in reply:
                if "error" in reply:
                    raise AssertionError("QMP %s: %s" % (name, reply["error"]))
                return reply["return"]

    def close(self) -> None:
        self.sock.close()


@unittest.skipIf(os.environ.get("THIMSY_QEMU") != "1", "THIMSY_QEMU=1 is not set (E.9)")
class QemuBootTest(unittest.TestCase):
    """The checks of one boot, in the order of their names."""

    work: Path
    out: Path
    proc: "subprocess.Popen[bytes]"
    console: Console
    root: Optional[RootShell] = None
    qmp: Optional[Qmp] = None

    @classmethod
    def setUpClass(cls) -> None:
        missing = _missing()
        if missing is not None:
            raise AssertionError("nothing was booted: " + missing)
        assert SH is not None
        cls.work = Path(tempfile.mkdtemp(prefix="thimsy-qemu-"))
        cls.addClassCleanup(shutil.rmtree, str(cls.work), True)
        named = os.environ.get("THIMSY_QEMU_ARTIFACTS")
        cls.out = Path(named).resolve() if named else Path(tempfile.mkdtemp(prefix="thimsy-qemu-artifacts-"))
        cls.out.mkdir(parents=True, exist_ok=True)
        print("artifacts: %s" % cls.out)
        cls.proc = subprocess.Popen(
            SH + [RUN_QEMU.as_posix(), "--images", str(IMAGES), "--work", str(cls.work / "card.img"),
                  "--qmp", str(cls.work / "qmp.sock"), "--panel", "%dx%d" % SCREEN],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        cls.addClassCleanup(cls.stop)
        assert cls.proc.stdout is not None and cls.proc.stdin is not None
        cls.console = Console(cls.proc.stdout, cls.proc.stdin, cls.out / "serial.log")

    @classmethod
    def stop(cls) -> None:
        if cls.qmp is not None:
            cls.qmp.close()
        if cls.proc.poll() is None:
            cls.proc.kill()
        cls.proc.wait()
        if cls.root is not None:   # as the console had it, however far the boot came
            (cls.out / "nano.log").write_text("\n".join(cls.root.nano_log()) + "\n", encoding="utf-8")

    def shell(self) -> RootShell:
        if self.root is None:
            self.fail("no root shell: see test_02_login")
        return self.root

    def picture(self, name: str) -> Picture:
        """The screen now, kept as NAME.png."""
        if self.qmp is None:
            type(self).qmp = Qmp(str(self.work / "qmp.sock"))
        assert self.qmp is not None
        ppm = self.work / "screen.ppm"
        self.qmp.cmd("screendump", filename=str(ppm))
        shot = Picture(ppm.read_bytes())
        (self.out / (name + ".png")).write_bytes(shot.png())
        return shot

    def drawn_picture(self, name: str, timeout: float) -> Picture:
        """The screen once something is drawn on it, or as it is when TIMEOUT is over."""
        end = time.monotonic() + timeout
        while True:
            shot = self.picture(name)
            if not shot.flat() or time.monotonic() > end:
                self.assertFalse(shot.flat(), "%s.png is one flat colour" % name)
                return shot
            time.sleep(5)

    def press(self, qcode: str) -> None:
        assert self.qmp is not None, "no QMP: see test_04_screen"
        self.qmp.cmd("send-key", keys=[{"type": "qcode", "data": qcode}])

    def test_01_boot(self) -> None:
        self.console.wait(RCS_DONE, TIMEOUT)
        self.console.wait(NANO_STARTED, TIMEOUT)

    def test_02_login(self) -> None:
        root = RootShell(self.console)
        root.login("thimsy")   # a dev image's own (D50ssh)
        type(self).root = root
        # Never sleep: the home would after a minute without input, and nothing wakes this machine
        # again (its power button is no wake source), so the console would be gone too.
        self.assertEqual(root.run("thimsy-prop set %s 2147483647" % SCREEN_TIMEOUT)[0], 0)
        root.follow_nano_log()

    def test_03_nano_starts_the_wizard(self) -> None:
        root = self.shell()
        self.console.wait(WIZARD_STARTED, TIMEOUT)
        self.console.wait(FIRST_FLIP, TIMEOUT)
        self.assertEqual(root.run("dmesg | grep '%s'" % NANO_EXITED)[1], [])

    def test_04_screen(self) -> None:
        shot = self.drawn_picture("wizard", 180)
        self.assertEqual((shot.width, shot.height), SCREEN)

    def test_05_enter_moves_the_wizard_on(self) -> None:
        # The greeting, then the languages: choosing one is in Nano's log. A press while a page
        # comes in is not taken, so it is pressed until then.
        self.shell()
        mark, end = self.console.mark(), time.monotonic() + 240
        while not any(LANGUAGE_CHOSEN in line for line in self.console.since(mark)):
            self.assertLess(time.monotonic(), end, "Enter did not take the wizard past its languages")
            self.press("ret")
            time.sleep(25)
            self.picture("wizard-next")
        self.drawn_picture("wizard-next", 60)

    def test_06_no_egl_faults(self) -> None:
        root = self.shell()
        log = root.nano_log()
        self.assertTrue(log, "nothing of %s on the console" % NANO_LOG)
        self.assertEqual(egl_faults(log), [])

    def test_07_games_drive_at_the_first_start(self) -> None:
        root = self.shell()
        root.poll("thimsy-prop get sys.thimsy.boot.deferred_done 0", lambda rc, out: out == ["1"], TIMEOUT)
        steps = root.run("cat /run/thimsy/boot/setup.log")[1]
        steps = [s for s in steps if s != "Preparing PortMaster."]   # D61ports', which begins now
        self.assertEqual(steps[-1:], ["The games drive is ready."], steps)
        self.assertEqual(root.run("test -b /dev/vda6")[0], 0, "no /dev/vda6")
        found: List[Tuple[str, str]] = []

        def mounted(_rc: int, out: List[str]) -> bool:
            found[:] = mounts_of(out, "/dev/vda6")
            return bool(found)
        root.poll("cat /proc/mounts", mounted, 120)
        self.assertEqual(len(found), 1, found)
        folder, fs = found[0]
        self.assertRegex(folder, r"^/storage/[0-9A-F]{4}-[0-9A-F]{4}$")
        self.assertEqual(fs, "exfat")
        rc, text = root.run("cat /run/thimsy/volumes.json")
        drives = {v["path"]: v["state"] for v in json.loads("\n".join(text))["volumes"]}
        self.assertEqual(drives, {folder: "mounted"})
        if root.run("test -d /usr/share/thimsy/pack-ins/ROMs")[0] == 0:
            missing = root.run("cd /usr/share/thimsy/pack-ins && find ROMs -type f | "
                               "while IFS= read -r f; do [ -f \"%s/$f\" ] || echo \"$f\"; done" % folder, 180)[1]
            self.assertEqual(missing, [], "pack-in games that are not on the drive")
        else:   # the system has only their index (linux/docs/programs.md 2): each game and picture it names
            rc, out = root.run(INDEXED_FILES % folder, 180)
            self.assertEqual((rc, out[:-1]), (0, []), "of the pack-in games, not on the drive")
            self.assertGreater(int(out[-1]), 0, "the index names no games")

    def test_08_network_eth0_has_an_address(self) -> None:
        rc, out = self.shell().poll("ip -4 -o addr show dev eth0 scope global",
                                    lambda rc, out: bool(inet_addresses(out)), 90)
        self.assertEqual(len(inet_addresses(out)), 1, out)

    def test_09_home_after_the_wizard(self) -> None:
        # As Nano's finishSetupWizard leaves it. A wizard on the screen does not hold a launch up
        # (the session starts it), but the launches below are to come back to the home.
        root = self.shell()
        for key, value in (("persist.gammaos.nano.setup_done", "1"), ("persist.gammaos.nano.dp_wizard", "0")):
            self.assertEqual(root.run("thimsy-prop set %s %s" % (key, value))[0], 0, key)
        mark = self.console.mark()
        root.run("thimsy-prop set sys.thimsy.session.request 95:restart-nano")
        self.console.wait(FIRST_FLIP, TIMEOUT, mark)
        self.assertEqual([line for line in root.nano_log(mark) if WIZARD_STARTED in line], [])
        first = self.drawn_picture("home-first", 240)
        time.sleep(3)   # Nano's log reaches the console a little later
        early = not any(SYSTEM_SHOWN in line for line in root.nano_log(mark))
        # Its first frame comes before the games are read ("Scanning for games..."). The first system
        # with games must then take its place without a button press.
        self.console.wait(GAMES_READ, TIMEOUT, mark)
        self.console.wait(SYSTEM_SHOWN, TIMEOUT, mark)
        if not early:   # the first picture came after the games: it may be the finished home
            self.drawn_picture("home", 60)
            return
        end = time.monotonic() + 180
        while self.picture("home").differs(first) < 0.01:
            self.assertLess(time.monotonic(), end, "home.png is still the picture from before the games were read")
            time.sleep(5)

    def test_10_root_orders(self) -> None:
        for kind in ("standalone", "app"):
            with self.subTest(kind=kind):
                self.probe_launch(kind)

    def probe_launch(self, kind: str) -> None:
        """root_orders_probe.sh as a launch of this kind, through thimsy-session as any."""
        self.shell()
        mark = self.console.mark()
        for line in probe_commands(kind):
            self.console.send(line + "\n")
            time.sleep(0.02)
        self.console.wait(PROBE_OVER, 300, mark)
        got = probe_results(self.console.since(mark))
        self.console.send("rm -f /storage/ports/probe.* /storage/.config/thimsy/emulators/probe-%s.json\n" % kind)
        self.console.wait(FIRST_FLIP, TIMEOUT, mark)   # the launch over, Nano is back
        self.assertEqual(got, probe_expectations())

    def test_11_padd_comes_back(self) -> None:
        root = self.shell()
        # The event nodes padd holds; the ones it made itself read "/dev/.thimsy-padd/event0 (deleted)".
        held = "ls -l /proc/$(cat /run/thimsy/padd.pid)/fd 2>/dev/null | grep -c '/event[0-9]'"
        before = root.run(held)[1]
        self.assertGreater(int(before[0]), 0)
        first = root.run("cat /run/thimsy/padd.pid")[1]
        root.run("kill -9 $(cat /run/thimsy/padd.pid)")
        root.poll("cat /run/thimsy/padd.pid", lambda rc, out: rc == 0 and out != first, 60)
        rc, out = root.poll(held, lambda rc, out: out == before, 60)
        self.assertEqual(out, before, root.run("tail -n 5 /run/thimsy/log/padd.log")[1])

    def test_12_the_logs_are_on_the_card(self) -> None:
        # S00devlog (CU-FIRST-BOOT-17): this start's logs, where Linux and where Windows can read them.
        root = self.shell()
        rc, out = root.poll("ls /storage/.bootlog/1 /storage/.bootlog/1/log",
                            lambda rc, out: {"dmesg.txt", "state.txt", "session.log"} <= set(" ".join(out).split()), 60)
        self.assertEqual(rc, 0, out)
        rc, out = root.poll("ls -l /storage/*-*/thimsy-boot-log.tar.gz", lambda rc, out: rc == 0, 360)
        self.assertEqual(rc, 0, out)
        self.assertEqual(root.run("thimsy-prop get persist.thimsy.usb.debug 0")[1], ["1"])

    def test_13_poweroff(self) -> None:
        root = self.shell()
        print("boot clock:")
        for line in root.run("cd /run/thimsy/boot && grep -H . s0* rcs-done deferred-*")[1]:
            print("  " + line)
        for name in ("boot.log", "firstboot.log", "session.log", "deferred.log"):
            rc, text = root.run("cat /run/thimsy/log/" + name, 180)
            if rc == 0:
                (self.out / name).write_text("\n".join(text) + "\n", encoding="utf-8")
        (self.out / "dmesg.log").write_text("\n".join(root.run("dmesg", 180)[1]) + "\n", encoding="utf-8")
        root.run("dmesg -n 7")   # the end is on the console again
        self.console.send("thimsy-prop set sys.powerctl shutdown\n")
        self.assertEqual(self.proc.wait(timeout=300), 0)


class Guest(io.RawIOBase):
    """A serial getty and root's shell, as far as RootShell.login goes: what is typed is echoed,
    and each command is answered as the shell would."""

    def __init__(self, out: IO[bytes], asks: bool) -> None:
        self.out, self.asks = out, asks
        self.state = "login"
        self.password: Optional[str] = None

    def write(self, data: bytes) -> int:   # type: ignore[override]
        text = bytes(data).decode().rstrip("\n")
        if self.state == "login":
            self.out.write(b"\r\nthimsy login: " if not text else text.encode() + b"\r\n")
            if text:
                self.state = "password" if self.asks else "shell"
                self.out.write(b"Password: " if self.asks else b"# ")
        elif self.state == "password":
            self.password = text
            self.state = "shell"
            self.out.write(b"\r\n# ")
        else:
            tag = "sh%d" % int(re.search(r"s/\^/s''h(\d+): /", text).group(1))   # type: ignore[union-attr]
            answers = {"id -u": ["0"], "echo a": ["a"]}
            said = [a for c, a in answers.items() if text.startswith("{ " + c)]
            lines = (said[0] if said else []) + ["", "rc=0"]
            self.out.write((text + "\r\n" + "".join("%s: %s\r\n" % (tag, ln) for ln in lines) + "# ").encode())
        return len(data)


class ConsoleTest(unittest.TestCase):
    """What the boot test reads from the console and the screen, without QEMU."""

    @unittest.skipIf(SH is None, "no POSIX shell found")
    def test_a_command_and_its_answer(self) -> None:
        assert SH is not None
        for command, want in (("echo one; echo two; false", (1, ["one", "two"])),
                              ("printf no-line-end", (0, ["no-line-end"])),
                              ("true", (0, [])), ("echo; echo 'rc of x'", (0, ["", "rc of x"])),
                              ("cd /nowhere-at-all 2>/dev/null || (exit 7)", (7, []))):
            typed = shell_line(command, "sh12")
            r = subprocess.run(SH + ["-c", typed], stdout=subprocess.PIPE, universal_newlines=True, timeout=60)
            self.assertEqual(shell_output(["# " + typed] + r.stdout.splitlines(), "sh12"), want, command)

    @unittest.skipIf(SH is None, "no POSIX shell found")
    def test_the_indexed_games_that_are_missing(self) -> None:
        assert SH is not None
        with tempfile.TemporaryDirectory() as tmp:
            top, drive = Path(tmp).as_posix(), Path(tmp) / "drive"
            text = json.dumps({"items": [
                {"rom": "@GAMES@/ROMs/gb/A Game (v1.0).gb", "box": "@GAMES@/ES-DE/a.png", "desc": "Its $HOME"},
                {"rom": "@GAMES@/ROMs/nes/B.nes", "box": "@GAMES@/ES-DE/a.png"},
                {"rom": "/data/system/C.scummvm"}]}, indent=2)
            (Path(tmp) / "index.json").write_text(text, encoding="utf-8")
            for name, data in (("ROMs/gb/A Game (v1.0).gb", "a"), ("ES-DE/a.png", "a"), ("ROMs/nes/B.nes", "")):
                (drive / name).parent.mkdir(parents=True, exist_ok=True)
                (drive / name).write_text(data, encoding="utf-8")
            command = INDEXED_FILES.replace("/usr/share/thimsy/pack-ins/nano-", top + "/") % drive.as_posix()
            r = subprocess.run(SH + ["-c", shell_line(command, "sh4")], stdout=subprocess.PIPE,
                               universal_newlines=True, timeout=60)
        self.assertEqual(shell_output(r.stdout.splitlines(), "sh4"), (0, ["@GAMES@/ROMs/nes/B.nes", "3"]))

    def test_an_answer_among_other_lines(self) -> None:
        typed = shell_line("ls", "sh3")
        lines = ["sh2: rc=0", "# " + typed, "nanolog: W/NanoMenu: AHB flip #9", "# sh3: a", "sh33: rc=5", "sh3: b"]
        self.assertIsNone(shell_output(lines, "sh3"))
        self.assertEqual(shell_output(lines + ["sh3: rc=0", "sh3: later"], "sh3"), (0, ["a", "b"]))

    def console(self, *parts: bytes) -> Tuple[Console, IO[bytes]]:
        """A console that has printed PARTS, and what writes to it."""
        r, w = os.pipe()
        reader, writer = os.fdopen(r, "rb", 0), os.fdopen(w, "wb", 0)
        console = Console(reader, io.BytesIO())
        # Last first: the reader is closed only when the thread is off it.
        self.addCleanup(reader.close)
        self.addCleanup(console.thread.join)
        self.addCleanup(writer.close)
        for part in parts:
            writer.write(part)
        return console, writer

    def test_prompts_and_lines(self) -> None:
        console, writer = self.console(b"[   23.1] thimsy: rcS done\r\n", b"\r\nthimsy login: ", b"root\r\nPassword: ")
        self.assertEqual(console.wait("assword: ", 10), "Password: ")
        self.assertEqual(console.lines, ["[   23.1] thimsy: rcS done", "", "thimsy login: ", "root", "Password: "])
        # Waiting takes nothing away, and a mark leaves out what was before it.
        self.assertIn("rcS done", console.wait(RCS_DONE, 10))
        mark = console.mark()
        with self.assertRaisesRegex(AssertionError, "no 'rcS done' within"):
            console.wait("rcS done", 0.2, mark)
        writer.write(b"[  300.0] thimsy: rcS done\r\n")
        self.assertIn("300.0", console.wait("rcS done", 10, mark))

    def test_the_end_of_qemu_ends_a_wait(self) -> None:
        console, writer = self.console(b"last words")
        writer.close()
        t0 = time.monotonic()
        with self.assertRaisesRegex(AssertionError, "QEMU ended before"):
            console.wait("more", 60)
        self.assertLess(time.monotonic() - t0, 30)
        self.assertEqual(console.lines, ["last words"])

    def test_logging_in(self) -> None:
        """With and without a password; then commands are answered."""
        for asks in (True, False):
            with self.subTest(asks=asks):
                console, writer = self.console(b"\r\nthimsy login: ")
                console.stdin = Guest(writer, asks)
                root = RootShell(console)
                root.login("thimsy")
                self.assertEqual(root.run("echo a"), (0, ["a"]))
                self.assertEqual(console.stdin.password, "thimsy" if asks else None)

    def test_nanos_log(self) -> None:
        console, _ = self.console(b"# tail -F x | sed 's/^/nano''log: /' &\r\n",
                                  b"# nanolog: NanoMenu: setup wizard started\r\n", b"sh4: nanolog\r\n", b"end\r\n")
        console.wait("end", 10)
        self.assertEqual(RootShell(console).nano_log(), ["NanoMenu: setup wizard started"])

    def test_egl_faults(self) -> None:
        """The ways the first image's Nano had no display, a card that takes no format, and lines that
        say there is a display."""
        bad = ["virtio_gpu: driver missing", "libEGL warning: DRI2: failed to create screen",
               "NanoMenu: DRM-direct pbuffer EGL setup failed on this device (config=(nil) surface=(nil))",
               "ThimsyDrmGbm: DRM zero-copy (primary[0]): ADDFB2 failed: No such file or directory",
               "ThimsyDrmGbm: DRM zero-copy (primary[0]): ADDFB2 of XR24 failed: No such file or directory",
               "ThimsyDrmGbm: DRM zero-copy (primary[1]): ADDFB2 of AR24 failed: Invalid argument",
               "ThimsyDrmGbm: gbm_bo_create(primary[0], 640x480 AR24 linear scanout) failed: Out of memory",
               "ThimsyDrmGbm: DRM zero-copy (primary[0]): EGL_EXT_image_dma_buf_import missing",
               "ThimsyDrmGbm: DRM zero-copy (primary[0]): texture from the dma-buf image failed (gl 0x0, fbo 0x0)"]
        good = ["ThimsyDrmGbm: DRM zero-copy (primary[0]): ADDFB2 of AB24 failed: No such file or directory",
                "ThimsyDrmGbm: DRM zero-copy (primary[0]): gbm 640x480 XR24 stride 2560 mod 0x0 -> fb 42, fbo 1",
                "NanoMenu AHB flip #0 slot=0 sync=glFinish: wait=2us", "NanoMenu: setup wizard started",
                "netlink: failed to open the socket", "EGL: 1.5, softpipe"]
        self.assertEqual(egl_faults(good + bad), bad)
        gbm = "ThimsyDrmGbm: gbm device on DRM fd 9 (drm)"
        self.assertEqual(egl_faults([bad[0], "netlink: ready", gbm, bad[0], gbm]), [])
        self.assertEqual(egl_faults([bad[0], bad[0], gbm, bad[1], gbm]), [bad[0], bad[1]])

    def test_mounts(self) -> None:
        mounts = ["/dev/root / erofs ro 0 0", "/dev/vda4 /storage ext4 rw,noatime 0 0",
                  "/dev/vda6 /storage/1234-ABCD exfat rw,uid=1000 0 0", "short"]
        self.assertEqual(mounts_of(mounts, "/dev/vda6"), [("/storage/1234-ABCD", "exfat")])
        self.assertEqual(mounts_of(mounts, "/dev/vda5"), [])

    def test_addresses(self) -> None:
        up = "2: eth0    inet 10.0.2.15/24 brd 10.0.2.255 scope global eth0\\       valid_lft forever"
        self.assertEqual(inet_addresses([up, "3: wlan0    inet6 fe80::1/64 scope link"]), ["10.0.2.15"])
        self.assertEqual(inet_addresses(["Device \"eth0\" does not exist."]), [])

    @staticmethod
    def ppm(width: int, height: int, dots: int, body: bytes = b"\x10\x20\x30") -> bytes:
        return b"P6\n%d %d\n255\n" % (width, height) + b"\xff\xff\xff" * dots + body * (width * height - dots)

    def test_pictures(self) -> None:
        self.assertTrue(Picture(self.ppm(64, 48, 0)).flat())
        # 16x16 pixels on the 1280x800 screen of the first image: as good as nothing.
        self.assertTrue(Picture(self.ppm(1280, 800, 256)).flat())
        shot = Picture(self.ppm(64, 48, 300))
        self.assertFalse(shot.flat())
        self.assertAlmostEqual(shot.drawn(), 300 / (64 * 48.0))
        self.assertEqual(shot.differs(shot), 0.0)
        self.assertAlmostEqual(shot.differs(Picture(self.ppm(64, 48, 0))), 300 / (64 * 48.0))
        self.assertEqual(shot.differs(Picture(self.ppm(48, 64, 300))), 1.0)
        for data in (b"P5\n1 1\n255\n\0", self.ppm(64, 48, 0)[:-1]):
            with self.assertRaises(ValueError):
                Picture(data)
        # A colour whose bytes are white space is not part of the header.
        self.assertEqual(len(Picture(self.ppm(4, 4, 0, b"\n \n")).rgb), 48)

    def test_png(self) -> None:
        png = Picture(self.ppm(5, 3, 2)).png()
        self.assertEqual(png[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(struct.unpack(">II", png[16:24]), (5, 3))
        at = png.index(b"IDAT")
        size, = struct.unpack(">I", png[at - 4:at])
        rows = zlib.decompress(png[at + 4:at + 4 + size])
        self.assertEqual(rows[:7], b"\0" + b"\xff" * 6)
        self.assertEqual(len(rows), 3 * (1 + 15))

    def test_the_markers_are_in_the_sources(self) -> None:
        """A line that is reworded where it is written would leave the boot test waiting."""
        def text(path: str) -> str:
            return (REPO / path).read_text(encoding="utf-8")
        rcs = text("linux/board/common/rootfs-overlay/etc/init.d/rcS")
        self.assertRegex(rcs, r'thimsy_kmsg "rcS done')
        session = text("linux/src/thimsy-session/src/Session.cpp")
        for marker in (NANO_STARTED, NANO_EXITED):
            self.assertIn('kmsg("%s (' % marker[len("thimsy-session: "):], session)
        self.assertIn(NANO_LOG, text("nano/platform/linux/main_linux.cpp"))
        self.assertIn(WIZARD_STARTED, text("nano/NanoMenuSetupWizard.cpp"))
        self.assertIn("NanoMenu AHB flip #%d ", text("nano/NanoMenuDrm.cpp"))
        self.assertIn(LANGUAGE_CHOSEN, text("nano/NanoMenuStrings.cpp"))
        self.assertIn(GAMES_READ, "".join(p.read_text(encoding="utf-8") for p in sorted((REPO / "nano").glob("*.cpp"))))
        self.assertIn("esde: adopted %s theme (sys='", "".join(
            p.read_text(encoding="utf-8") for p in sorted((REPO / "nano").glob("*.cpp"))))
        self.assertIn('"%s"' % SCREEN_TIMEOUT, text("nano/platform/linux/Settings.cpp"))


class ProbeTest(unittest.TestCase):
    """root_orders_probe.sh itself; what it finds is the QEMU test's."""

    def test_the_checks(self) -> None:
        want = probe_expectations()
        refused = {n for n, w in want.items() if w == "refused"}
        # Each way to one of root's orders that ROOT-ORDERS closes has its check.
        self.assertLessEqual({"root", "nano-group", "store-run", "store-persist", "settings-folder", "reset-flag",
                              "launch-file", "link-to-settings", "nano-root", "signal-nano", "signal-session", "keys-write", "uinput", "disks",
                              "ssh-loopback", "ssh-loopback6", "ssh-own-address"}, refused)
        self.assertLessEqual({"internal-storage", "emulator-settings", "tmp", "pad-read", "time-zone"},
                             set(want) - refused)

    def test_what_it_stands_on_is_in_the_image(self) -> None:
        probe = PROBE.read_text(encoding="utf-8")
        inittab = (LINUX / "board/common/rootfs-overlay/etc/inittab").read_text(encoding="utf-8")
        self.assertIn(":respawn:/usr/libexec/thimsy/session\n", inittab)
        self.assertIn("$(pidof session)", probe)
        self.assertNotRegex(probe, r"(?m)^[^#\n]*\bnc\b")   # busybox.fragment has none
        self.assertIn("select BR2_PACKAGE_BASH\n",
                      (LINUX / "package/thimsy-portmaster/Config.in").read_text(encoding="utf-8"))

    def test_the_session_waits_longer_than_the_stage(self) -> None:
        # The stage holds a game back for the software driver; the session ends a stage that asks for none.
        def ms(path: str, name: str) -> int:
            m = re.search(r"\b%s = (\d+);" % name, (LINUX / "src" / path).read_text(encoding="utf-8"))
            assert m, name
            return int(m.group(1))
        self.assertGreaterEqual(ms("thimsy-session/src/modules/Launch.h", "kSpawnWaitSoftwareMs"),
                                ms("thimsy-stage/src/core/StageCore.h", "cardFreeMs") + 10000)

    @unittest.skipIf(SH is None, "no POSIX shell found")
    def test_parses(self) -> None:
        assert SH is not None
        r = subprocess.run(SH + ["-n", PROBE.as_posix()], stderr=subprocess.PIPE, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_the_end_is_not_what_was_typed(self) -> None:
        # The console echoes every line, so a marker in one would end the wait before the probe ran.
        for kind in ("standalone", "app"):
            for line in probe_commands(kind):
                self.assertNotIn(PROBE_OVER, line)
                self.assertIsNone(re.match(r"probe-line ", line))
        if SH is not None:
            last = probe_commands("app")[-1].rsplit("; ", 1)[1]
            r = subprocess.run(SH + ["-c", last], stdout=subprocess.PIPE, universal_newlines=True, timeout=60)
            self.assertEqual(r.stdout.strip(), PROBE_OVER)

    def test_nano_is_told_to_exit_once_the_launch_is_held(self) -> None:
        # The session starts a launch when Nano has gone, and Nano goes only after a request of its own.
        lines = probe_commands("standalone")
        asks = next(i for i, ln in enumerate(lines) if "sys.thimsy.session.request" in ln)
        self.assertIn("kill $(cat /run/thimsy/nano.pid)", lines[asks + 1])
        self.assertIn(HOLD_LINE, lines[asks + 1])
        launch = (LINUX / "src/thimsy-session/src/modules/Launch.cpp").read_text(encoding="utf-8")
        self.assertIn('ctx.log("launch of " + a_.spec.definition + " (" + a_.spec.kind + ") %s");' % HOLD_LINE, launch)

    @unittest.skipIf(SH is None, "no POSIX shell found")
    def test_the_typed_lines_parse(self) -> None:
        assert SH is not None
        r = subprocess.run(SH + ["-n"], input="\n".join(probe_commands("app")).encode(), stderr=subprocess.PIPE,
                           timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)

    @unittest.skipIf(SH is None, "no POSIX shell found")
    def test_it_finds_a_program_of_nanos(self) -> None:
        """The checks on Nano's side name a process that is there: the session removes nano.pid
        before a launch starts."""
        assert SH is not None
        text = PROBE.read_text(encoding="utf-8")
        self.assertNotIn("nano.pid", text)
        body = text[text.index("proc=${PROBE_PROC"):text.index("in_group_nano() {")]
        with tempfile.TemporaryDirectory() as d:
            for pid, uid in (("12", 0), ("340", 1000), ("345", 1001)):
                (Path(d) / pid).mkdir()
                (Path(d) / pid / "status").write_bytes(b"Name:\tx\nUid:\t%d\t%d\t%d\t%d\n" % ((uid,) * 4))
            env = dict(os.environ, PROBE_PROC=Path(d).as_posix())
            r = subprocess.run(SH + ["-c", body + "\nnano_pid"], env=env, stdout=subprocess.PIPE,
                               universal_newlines=True, timeout=60)
            self.assertEqual(r.stdout.strip(), "340")
            shutil.rmtree(str(Path(d) / "340"))
            r = subprocess.run(SH + ["-c", body + "\nnano_pid"], env=env, stdout=subprocess.PIPE,
                               universal_newlines=True, timeout=60)
            self.assertEqual(r.stdout.strip(), "")

    @unittest.skipIf(SH is None, "no POSIX shell found")
    def test_the_verdicts(self) -> None:
        """A check that succeeds is REACHED or works, one that fails is refused or BROKEN."""
        assert SH is not None
        text = PROBE.read_text(encoding="utf-8")
        head = text[:text.index("# opens_write FILE")]
        with tempfile.TemporaryDirectory() as d:
            script, out = Path(d) / "p.sh", Path(d) / "out"
            script.write_bytes((head + "must_not a true\nmust_not b false\nmust c true\nmust d false\n").encode())
            subprocess.run(SH + [script.as_posix(), out.as_posix()], check=True, timeout=60)
            self.assertEqual(out.read_text().split("\n")[:4], ["REACHED a", "refused b", "works c", "BROKEN d"])


@unittest.skipIf(SH is None, "no POSIX shell found")
class RunQemuScriptTest(unittest.TestCase):
    """run-qemu.sh's command line (E.9), without QEMU."""

    def dry(self, *args: str) -> str:
        assert SH is not None
        env = dict(os.environ)
        env.pop("QEMU", None)
        r = subprocess.run(SH + [RUN_QEMU.as_posix(), "--dry-run"] + list(args), env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           universal_newlines=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout)
        return r.stdout.strip()

    def test_parses(self) -> None:
        assert SH is not None
        r = subprocess.run(SH + ["-n", RUN_QEMU.as_posix()], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, universal_newlines=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout)

    def test_e9_command_line(self) -> None:
        out = self.dry("--images", "/imgs", "--qmp", "/tmp/q.sock")
        self.assertTrue(out.startswith("qemu-system-aarch64 -M virt "), out)
        for part in ("-smp 4", "-m 1024", "-nographic", "-no-reboot", "-kernel /imgs/Image",
                     "-append '%s'" % E9_APPEND,
                     "-drive file=/imgs/thimsy-qemu-virt.run.img,if=virtio,format=raw",
                     "-device virtio-gpu-pci,xres=640,yres=480", "-device virtio-keyboard-pci",
                     # an empty PXE ROM: QEMU 8.2.2 in Ubuntu does not start without the file
                     "-device virtio-net-pci,netdev=net0,romfile= ",
                     "-qmp unix:/tmp/q.sock,server,nowait"):
            self.assertIn(part, out)
        self.assertRegex(out, r"-accel (tcg -cpu max|kvm -cpu host)")

    def test_options(self) -> None:
        out = self.dry("--kernel", "/k/Image", "--card", "/c/card.img", "--in-place",
                       "--append", "loglevel=7", "--smp", "2", "--mem", "2048", "--", "-s")
        self.assertIn("-kernel /k/Image", out)
        self.assertIn("-drive file=/c/card.img,if=virtio,format=raw", out)
        self.assertIn("-append '%s loglevel=7'" % E9_APPEND, out)
        self.assertIn("-smp 2 -m 2048", out)
        self.assertTrue(out.endswith(" -s"), out)
        self.assertNotIn("-qmp", out)

    def test_panel(self) -> None:
        self.assertIn("-device virtio-gpu-pci,xres=1280,yres=800 ", self.dry("--panel", "1280x800"))
        dev = json.loads((LINUX / "board/qemu-aarch64-virt/devices/qemu-virt.json").read_text(encoding="utf-8"))
        self.assertIn("-device virtio-gpu-pci,xres=%(width)d,yres=%(height)d " % dev["panel"], self.dry())

    def test_help_is_the_usage_text(self) -> None:
        assert SH is not None
        out = subprocess.run(SH + [RUN_QEMU.as_posix(), "--help"], stdout=subprocess.PIPE,
                             universal_newlines=True, timeout=60).stdout.strip().split("\n")
        self.assertTrue(out[0].startswith("Usage: "), out[0])
        self.assertRegex("\n".join(out), r"(?m)^ +--panel WxH ")
        self.assertIn("romfile=", "\n".join(out))   # to the header's last line, and no further
        self.assertNotIn("set -eu", out)

    def test_bad_arguments(self) -> None:
        assert SH is not None
        for args in (["--grow", "x"], ["--bogus"], ["--kernel"], ["--panel"], ["--panel", "640"],
                     ["--panel", "x480"], ["--panel", "640x"], ["--panel", "640x480x2"],
                     ["--panel", "640x480,edid=off"]):
            r = subprocess.run(SH + [RUN_QEMU.as_posix(), "--dry-run"] + args,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               universal_newlines=True, timeout=60)
            self.assertEqual(r.returncode, 2, (args, r.stdout))

    def test_device_json_maps_enter_to_south(self) -> None:
        dev = json.loads((LINUX / "board/qemu-aarch64-virt/devices/qemu-virt.json").read_text(
            encoding="utf-8"))
        self.assertEqual(dev["id"], "qemu-virt")
        self.assertIn({"source": "virtio-keyboard", "code": "KEY_ENTER", "to": "BTN_SOUTH"},
                      dev["pad"]["buttons"])


class AskedForTest(unittest.TestCase):
    """THIMSY_QEMU=1 without a card is a failure: skipped, the run would end with OK and nothing booted."""

    def test_no_card(self) -> None:
        with tempfile.TemporaryDirectory(prefix="thimsy-qemu-") as empty:
            env = dict(os.environ, THIMSY_QEMU="1", THIMSY_QEMU_IMAGES=empty)
            r = subprocess.run([sys.executable, "-B", str(Path(__file__).resolve()), "QemuBootTest"], env=env,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True, timeout=120)
        self.assertNotEqual(r.returncode, 0, r.stdout)   # 1, or 5 from Python 3.12 on
        self.assertIn("nothing was booted: ", r.stdout)


if __name__ == "__main__":
    unittest.main()
